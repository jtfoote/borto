/*
 * sensors.c
 *
 *  Created on: Oct 25, 2026
 *      Author: zachary
 */

/*
 * Implementation of ADC DMA readings, LM741 difference-amp current reconstruction,
 * physical unit conversions, and EMA filtering.
 */

#include "sensors.h"
#include "buck_converter.h"
#include "boost_converter.h"
#include "stm_to_rasp_pi.h"
#include "stm32g4xx_ll_adc.h"



// Private DMA buffers:
// adc_raw[0]  -> ADC1 Rank 1: Battery Current (LM741 diff-amp + 10k/10k divider)
// adc_raw[1]  -> ADC1 Rank 2: Battery / Buck Voltage (100k/10k divider to System GND)
// adc_raw[2]  -> ADC1 Rank 3: Internal VREFINT (optional; falls back to 3.3V if 0)
//
// adc2_raw[0] -> ADC2 Rank 1: Boost Voltage (divider to System GND)


#define ADC1_CHANNEL_COUNT  2   // Change to 3 once VREFINT is enabled as Rank 3 in CubeMX

static volatile uint16_t adc_raw[3]  = {0, 0, 0};
static volatile uint16_t adc2_raw[1] = {0};

// --- Rolling Average (EMA Filter) State Variables ---
static float filt_buck_current  = 0.0f;
static float filt_buck_voltage  = 24.0f;  // Pre-seeded near 24V target
static float filt_boost_voltage = 33.9f;  // Pre-seeded near 33.9V target

// --- Smoothing Factors (0.0 to 1.0) ---
#define ALPHA_CURRENT   0.25f  // Light filter for fast inner current loop
#define ALPHA_VOLTAGE   0.10f  // Moderate filter for outer voltage loops



void Sensors_Init_Start(ADC_HandleTypeDef *hadc) {
    if (hadc == NULL) return;

    // 1. Calibrate the STM32G4 ADC for accurate single-ended readings
    HAL_ADCEx_Calibration_Start(hadc, ADC_SINGLE_ENDED);

    // 2. Start ADC1 in DMA mode
    HAL_ADC_Start_DMA(hadc, (uint32_t*)adc_raw, ADC1_CHANNEL_COUNT);
}

void Sensors_Init_Start_Boost(ADC_HandleTypeDef *hadc2) {
    if (hadc2 == NULL) return;

    HAL_ADCEx_Calibration_Start(hadc2, ADC_SINGLE_ENDED);
    HAL_ADC_Start_DMA(hadc2, (uint32_t*)adc2_raw, 1);
}

float Sensors_Get_VDDA_Volts(void) {
    uint16_t raw_vref = adc_raw[2];

    // Uses 3.300V nominal until VREFINT is enabled as Rank 3 in CubeMX
    if (raw_vref == 0) {
        return ADC_VREF_NOMINAL_VOLTS;
    }

    uint32_t vdda_mv = __LL_ADC_CALC_VREFANALOG_VOLTAGE(raw_vref, LL_ADC_RESOLUTION_12B);
    return (float)vdda_mv * 0.001f;
}

float Sensors_Get_Buck_Current_Amps(void) {
    float vdda_volts = Sensors_Get_VDDA_Volts();
    float pin_voltage = ((float)adc_raw[0] / ADC_MAX_COUNTS) * vdda_volts;
    float v_viout = (CURR_DIFFAMP_DIV_GAIN * pin_voltage) - vdda_volts;

    // Pull sensitivity (slope) and zero-offset from borto_data[BATTERY]
    float slope  = (float)borto_data[BATTERY].sensor_slope * 0.001f;
    float offset = (float)borto_data[BATTERY].sensor_offset * 0.001f;

    float raw_amps = (slope != 0.0f) ? ((v_viout - offset) / slope) : 0.0f;

    filt_buck_current = (ALPHA_CURRENT * raw_amps) + ((1.0f - ALPHA_CURRENT) * filt_buck_current);

    // Update live telemetry in mA
    borto_data[BATTERY].current = (int16_t)(filt_buck_current * 1000.0f);
    return filt_buck_current;
}

float Sensors_Get_Buck_Voltage_Volts(void) {
    float vdda_volts = Sensors_Get_VDDA_Volts();
    float pin_voltage = ((float)adc_raw[1] / ADC_MAX_COUNTS) * vdda_volts;

    // Pull divider ratio (slope) and offset from borto_data[DC1]
    float slope  = (float)borto_data[DC1].sensor_slope * 0.001f;
    float offset = (float)borto_data[DC1].sensor_offset * 0.001f;

    float raw_volts = (pin_voltage * slope) + offset;

    filt_buck_voltage = (ALPHA_VOLTAGE * raw_volts) + ((1.0f - ALPHA_VOLTAGE) * filt_buck_voltage);

    // Update live telemetry in mV
    borto_data[DC1].voltage = (uint16_t)(filt_buck_voltage * 1000.0f);
    return filt_buck_voltage;
}

float Sensors_Get_Boost_Voltage_Volts(void) {
    float vdda_volts = Sensors_Get_VDDA_Volts();
    float pin_voltage = ((float)adc2_raw[0] / ADC_MAX_COUNTS) * vdda_volts;

    // Pull divider ratio (slope) and offset from borto_data[DC2]
    float slope  = (float)borto_data[DC2].sensor_slope * 0.001f;
    float offset = (float)borto_data[DC2].sensor_offset * 0.001f;

    float raw_volts = (pin_voltage * slope) + offset;

    filt_boost_voltage = (ALPHA_VOLTAGE * raw_volts) + ((1.0f - ALPHA_VOLTAGE) * filt_boost_voltage);

    // Update live telemetry in mV
    borto_data[DC2].voltage = (uint16_t)(filt_boost_voltage * 1000.0f);
    return filt_boost_voltage;
}

// Returns 1 if grid power is present, 0 if grid is lost
uint8_t Sensors_Is_Grid_Detected(void) {
    // Active-HIGH logic (3.3V = grid present).
    // Change GPIO_PIN_SET to GPIO_PIN_RESET if your circuit is active-LOW.
    return (HAL_GPIO_ReadPin(GRID_DETECT_GPIO_Port, GRID_DETECT_Pin) == GPIO_PIN_SET) ? 1U : 0U;
}

void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc) {
    if (hadc->Instance == ADC1) {
        float buck_v = Sensors_Get_Buck_Voltage_Volts();
        float batt_i = Sensors_Get_Buck_Current_Amps();

        borto_data[DC1].voltage     = (uint16_t)(buck_v * 1000.0f);
        borto_data[BATTERY].current = (int16_t)(batt_i * 1000.0f);
        grid_detected               = Sensors_Is_Grid_Detected();

        if (system_state == STATE_CHARGING) {
            Buck_Control_Task();
        }
    }
    else if (hadc->Instance == ADC2) {
        float boost_v = Sensors_Get_Boost_Voltage_Volts();
        borto_data[DC2].voltage = (uint16_t)(boost_v * 1000.0f);

        // Estimate battery voltage from Boost output + duty cycle (or M4 body diode in Standby)
        float est_batt_v = 0.0f;
        if (system_state == STATE_STANDBY || system_state == STATE_ERROR || system_state == STATE_SHUTDOWN) {
            est_batt_v = (boost_v > 1.0f) ? (boost_v + 0.7f) : 0.0f;
        } else {
            float boost_duty = (float)borto_data[DC2].duty_cycle * 0.001f; // %*10 -> decimal
            est_batt_v = boost_v * (1.0f - boost_duty);
        }
        borto_data[BATTERY].voltage = (uint16_t)(est_batt_v * 1000.0f);

        if (system_state == STATE_CHARGING || system_state == STATE_DISCHARGING || system_state == STATE_CHARGED) {
            Boost_Control_Task();
        }
    }
}
