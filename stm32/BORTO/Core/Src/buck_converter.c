/*
 * buck_converter.c
 *
 *  Created on: Oct 18, 2026
 *      Author: Zachary Barber
 */

#include "buck_converter.h"
#include "pi_controller.h"
#include "sensors.h"
#include "stm_to_rasp_pi.h"

// Hardware timer handle & PI controller instances
static TIM_HandleTypeDef *buck_htim = NULL;
static PI_Controller buck_voltage_ctrl;
static PI_Controller buck_current_ctrl;
static float last_duty_cycle = BUCK_MIN_DUTY_PCT;

// Live Expressions debug variables
volatile float buckdebug_measured_current = 0.0f;
volatile float buckdebug_measured_voltage = 0.0f;
volatile float buckdebug_duty_cycle       = 0.0f;

// Control limits & diode compensation
#define BUCK_MIN_TARGET_VOLTS    24.4f   // Absolute lowest battery voltage target
#define BUCK_DIODE_DROP_VOLTS     0.2f   // Forward drop across the F2 blocking diode
#define BUCK_DUTY_SLEW_PER_TICK   0.02f  // Max 0.02% per 50 us tick (400%/s)


void Buck_Init(TIM_HandleTypeDef *htim) {
    buck_htim = htim;
    if (buck_htim != NULL) {
        __HAL_TIM_SET_COMPARE(buck_htim, TIM_CHANNEL_1, 0);
    }
}

// Call this inside Buck_Init() or from main.c
void Buck_PI_Init(void) {
    // 1. Soft, overdamped gains so inner and outer loops do not oscillate
    PI_Init(&buck_voltage_ctrl, 0.2f, 2.0f, 0.0f, 2.0f, 0.00005f);
    PI_Init(&buck_current_ctrl, 0.2f, 5.0f, BUCK_MIN_DUTY_PCT, BUCK_MAX_DUTY_PCT, 0.00005f);

    // 2. Pre-seed integrator, slew limiter, and TIM1 CCR1 to 68% (~24.5V)
    if (buck_current_ctrl.Ki != 0.0f) {
        buck_current_ctrl.integral_sum = BUCK_MIN_DUTY_PCT / buck_current_ctrl.Ki;
    }
    last_duty_cycle = BUCK_MIN_DUTY_PCT;
    Buck_SetDutyCycle(BUCK_MIN_DUTY_PCT);
}

void Buck_Start(void) {
    if (buck_htim == NULL) return;
    // Do NOT reset CCR1 to 0 here; Buck_PI_Init() already pre-loaded it to 68%
    HAL_TIM_PWM_Start(buck_htim, TIM_CHANNEL_1);
    HAL_TIMEx_PWMN_Start(buck_htim, TIM_CHANNEL_1);
}

void Buck_Stop(void) {
    if (buck_htim == NULL) return;
    HAL_TIMEx_PWMN_Stop(buck_htim, TIM_CHANNEL_1);
    HAL_TIM_PWM_Stop(buck_htim, TIM_CHANNEL_1);
    __HAL_TIM_SET_COMPARE(buck_htim, TIM_CHANNEL_1, 0);
    __HAL_TIM_ENABLE(buck_htim); // Keep TIM1 running for ADC/DMA triggers in Standby
}

void Buck_Control_Task(void) {
    float measured_current = Sensors_Get_Buck_Current_Amps();
    float measured_voltage = Sensors_Get_Buck_Voltage_Volts();

    // 1. Read target battery voltage (mV -> V), enforce 24.4V floor, add 0.2V diode drop
    float target_batt_v = (float)borto_data[DC1].setpoint * 0.001f;
    if (target_batt_v < BUCK_MIN_TARGET_VOLTS) {
        target_batt_v = BUCK_MIN_TARGET_VOLTS;
    }
    float target_anode_v = target_batt_v + BUCK_DIODE_DROP_VOLTS;

    // 2. Dynamically update max current clamp from borto_data[BATTERY] (mA -> A)
    buck_voltage_ctrl.out_max = (float)borto_data[BATTERY].setpoint * 0.001f;

    // 3. Cascaded CC/CV PI control
    float commanded_current = PI_Update(&buck_voltage_ctrl, target_anode_v, measured_voltage);
    float target_duty_cycle = PI_Update(&buck_current_ctrl, commanded_current, measured_current);

    // 4. Slew-rate limit the duty cycle so spikes or offset edits cannot slam M2
    float delta = target_duty_cycle - last_duty_cycle;
    if (delta > BUCK_DUTY_SLEW_PER_TICK) {
        last_duty_cycle += BUCK_DUTY_SLEW_PER_TICK;
    } else if (delta < -BUCK_DUTY_SLEW_PER_TICK) {
        last_duty_cycle -= BUCK_DUTY_SLEW_PER_TICK;
    } else {
        last_duty_cycle = target_duty_cycle;
    }

    // 5. Update debug variables, telemetry struct, and hardware timer
    buckdebug_measured_current = measured_current;
    buckdebug_measured_voltage = measured_voltage;
    buckdebug_duty_cycle       = last_duty_cycle;

    borto_data[DC1].duty_cycle = (uint16_t)(last_duty_cycle * 10.0f);
    Buck_SetDutyCycle(last_duty_cycle);
}

volatile float compare_val_watch = 0;

void Buck_SetDutyCycle(float duty_percent) {
    // Clamp duty cycle within safe operating percentage bounds
    if (duty_percent < BUCK_MIN_DUTY_PCT) {
        duty_percent = BUCK_MIN_DUTY_PCT;
    } else if (duty_percent > BUCK_MAX_DUTY_PCT) {
        duty_percent = BUCK_MAX_DUTY_PCT;
    }

    uint16_t compare_val = (uint16_t)((duty_percent / 100.0f) * BUCK_TIMER_ARR);
    Buck_SetRawCompare(compare_val);

    compare_val_watch = compare_val;
}

volatile float compare_val_watchh = 0;

void Buck_SetRawCompare(uint16_t compare_val) {
    if (buck_htim == NULL) return;

    // Convert duty percentage limits into raw register limits
    uint16_t min_raw = (uint16_t)((BUCK_MIN_DUTY_PCT / 100.0f) * BUCK_TIMER_ARR);
    uint16_t max_raw = (uint16_t)((BUCK_MAX_DUTY_PCT / 100.0f) * BUCK_TIMER_ARR);

    // Enforce register-level clamping
    if (compare_val < min_raw) compare_val = min_raw;
    if (compare_val > max_raw) compare_val = max_raw;

    compare_val_watchh = compare_val;

    __HAL_TIM_SET_COMPARE(buck_htim, TIM_CHANNEL_1, compare_val);
}


