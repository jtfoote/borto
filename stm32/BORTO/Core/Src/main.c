/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

#include "boost_converter.h"
#include "buck_converter.h"
#include "sensors.h"
#include "inverter.h"
#include "stm_to_rasp_pi.h"
#include "stm32g4xx_hal_conf.h"

//#include "stm_to_rasp_pi.h"
#include <string.h>

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
ADC_HandleTypeDef hadc1;
ADC_HandleTypeDef hadc2;
DMA_HandleTypeDef hdma_adc1;
DMA_HandleTypeDef hdma_adc2;

TIM_HandleTypeDef htim1;
TIM_HandleTypeDef htim8;

UART_HandleTypeDef huart3;

/* USER CODE BEGIN PV */
// Initializing borto_data structure with default values
BORTOData_t borto_data[5] = {
    { .location = DC1,       .status = CHARGING, .error = NO_ERROR, .setpoint = 27900, .sensor_slope = 10819, .sensor_offset = 0    },
    { .location = BATTERY,   .status = CHARGING, .error = NO_ERROR, .setpoint = 500,  .sensor_slope = 293,   .sensor_offset = 1658  },
    { .location = DC2,       .status = CHARGING, .error = NO_ERROR, .setpoint = 30000, .sensor_slope = 12000, .sensor_offset = 0    },
    { .location = INVERTER,  .status = CHARGING, .error = NO_ERROR, .setpoint = 0,     .sensor_slope = 1000,  .sensor_offset = 0    },
    { .location = ENCLOSURE, .status = CHARGING, .error = NO_ERROR, .setpoint = 0,     .sensor_slope = 1000,  .sensor_offset = 0    }
};

// 2. UART RX Interrupt buffers and flags
#define RX_BUFFER_SIZE 64
uint8_t uart_rx_byte;                        // Single byte buffer for HAL_UART_Receive_IT
char uart_rx_working_buf[RX_BUFFER_SIZE];    // Fills up byte-by-byte inside the ISR
char uart_cmd_ready_buf[RX_BUFFER_SIZE];     // Holds the completed string for main() to parse
volatile uint8_t uart_rx_idx = 0;
volatile uint8_t pi_cmd_ready = 0;           // Flag: 1 = new command waiting to be parsed

BORTOCommand_t incoming_pi_cmd;
OperatingMode_t current_operating_mode = MODE_CHARGE;
uint8_t system_shutdown_latched = 0;

volatile SystemState_t system_state = STATE_STANDBY;
volatile uint8_t grid_detected = 0;

char uart_tx_buf[96];
uint32_t last_telemetry_tick = 0;
#define TELEMETRY_INTERVAL_MS 500
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_ADC1_Init(void);
static void MX_TIM1_Init(void);
static void MX_TIM8_Init(void);
static void MX_ADC2_Init(void);
static void MX_USART3_UART_Init(void);
void Update_And_Send_Telemetry(void);
/* USER CODE BEGIN PFP */

void process_pi_command(BORTOCommand_t *cmd);
void System_State_Machine(void);
static void set_all_status(Status_t new_status);

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_ADC1_Init();
  MX_TIM1_Init();
  MX_TIM8_Init();
  MX_ADC2_Init();
  MX_USART3_UART_Init();
  /* USER CODE BEGIN 2 */

  Boost_Init(&htim1);
  Boost_PI_Init();

  Buck_Init(&htim1);
  Buck_PI_Init();

  Inverter_Init(&htim8);

  HAL_TIM_Base_Start(&htim1);
  Sensors_Init_Start(&hadc1);
  Sensors_Init_Start_Boost(&hadc2);

  HAL_UART_Receive_IT(&huart3, &uart_rx_byte, 1);

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    if (pi_cmd_ready) {
        pi_cmd_ready = 0; // Reset the flag
        int parse_result = parse_command_from_pi(uart_cmd_ready_buf, &incoming_pi_cmd);
        if (parse_result == 0) {
            // Successfully parsed command, now handle it
            process_pi_command(&incoming_pi_cmd);
        } else {
            // Handle parsing error (e.g., log it, send error response, etc.)
        }

    }

    System_State_Machine();

    // Send telemetry for all 5 locations once every 500ms
	if ((HAL_GetTick() - last_telemetry_tick) >= TELEMETRY_INTERVAL_MS) {
		last_telemetry_tick = HAL_GetTick();
		Update_And_Send_Telemetry();
	}

    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = RCC_PLLM_DIV4;
  RCC_OscInitStruct.PLL.PLLN = 85;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ADC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC1_Init(void)
{

  /* USER CODE BEGIN ADC1_Init 0 */

  /* USER CODE END ADC1_Init 0 */

  ADC_MultiModeTypeDef multimode = {0};
  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */

  /* USER CODE END ADC1_Init 1 */

  /** Common config
  */
  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.GainCompensation = 0;
  hadc1.Init.ScanConvMode = ADC_SCAN_ENABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  hadc1.Init.LowPowerAutoWait = DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.NbrOfConversion = 2;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIG_T1_TRGO;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
  hadc1.Init.DMAContinuousRequests = ENABLE;
  hadc1.Init.Overrun = ADC_OVR_DATA_PRESERVED;
  hadc1.Init.OversamplingMode = DISABLE;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure the ADC multi-mode
  */
  multimode.Mode = ADC_MODE_INDEPENDENT;
  if (HAL_ADCEx_MultiModeConfigChannel(&hadc1, &multimode) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Regular Channel
  */
  sConfig.Channel = ADC_CHANNEL_1;
  sConfig.Rank = ADC_REGULAR_RANK_1;
  sConfig.SamplingTime = ADC_SAMPLETIME_47CYCLES_5;
  sConfig.SingleDiff = ADC_SINGLE_ENDED;
  sConfig.OffsetNumber = ADC_OFFSET_NONE;
  sConfig.Offset = 0;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Regular Channel
  */
  sConfig.Channel = ADC_CHANNEL_2;
  sConfig.Rank = ADC_REGULAR_RANK_2;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ADC1_Init 2 */

  /* USER CODE END ADC1_Init 2 */

}

/**
  * @brief ADC2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC2_Init(void)
{

  /* USER CODE BEGIN ADC2_Init 0 */

  /* USER CODE END ADC2_Init 0 */

  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC2_Init 1 */

  /* USER CODE END ADC2_Init 1 */

  /** Common config
  */
  hadc2.Instance = ADC2;
  hadc2.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
  hadc2.Init.Resolution = ADC_RESOLUTION_12B;
  hadc2.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc2.Init.GainCompensation = 0;
  hadc2.Init.ScanConvMode = ADC_SCAN_DISABLE;
  hadc2.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  hadc2.Init.LowPowerAutoWait = DISABLE;
  hadc2.Init.ContinuousConvMode = DISABLE;
  hadc2.Init.NbrOfConversion = 1;
  hadc2.Init.DiscontinuousConvMode = DISABLE;
  hadc2.Init.ExternalTrigConv = ADC_EXTERNALTRIG_T1_TRGO;
  hadc2.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
  hadc2.Init.DMAContinuousRequests = ENABLE;
  hadc2.Init.Overrun = ADC_OVR_DATA_PRESERVED;
  hadc2.Init.OversamplingMode = DISABLE;
  if (HAL_ADC_Init(&hadc2) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Regular Channel
  */
  sConfig.Channel = ADC_CHANNEL_7;
  sConfig.Rank = ADC_REGULAR_RANK_1;
  sConfig.SamplingTime = ADC_SAMPLETIME_47CYCLES_5;
  sConfig.SingleDiff = ADC_SINGLE_ENDED;
  sConfig.OffsetNumber = ADC_OFFSET_NONE;
  sConfig.Offset = 0;
  if (HAL_ADC_ConfigChannel(&hadc2, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ADC2_Init 2 */

  /* USER CODE END ADC2_Init 2 */

}

/**
  * @brief TIM1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM1_Init(void)
{

  /* USER CODE BEGIN TIM1_Init 0 */

  /* USER CODE END TIM1_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};
  TIM_BreakDeadTimeConfigTypeDef sBreakDeadTimeConfig = {0};

  /* USER CODE BEGIN TIM1_Init 1 */

  /* USER CODE END TIM1_Init 1 */
  htim1.Instance = TIM1;
  htim1.Init.Prescaler = 0;
  htim1.Init.CounterMode = TIM_COUNTERMODE_CENTERALIGNED1;
  htim1.Init.Period = 4166;
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim1, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_UPDATE;
  sMasterConfig.MasterOutputTrigger2 = TIM_TRGO2_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim1, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
  sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  sBreakDeadTimeConfig.OffStateRunMode = TIM_OSSR_DISABLE;
  sBreakDeadTimeConfig.OffStateIDLEMode = TIM_OSSI_DISABLE;
  sBreakDeadTimeConfig.LockLevel = TIM_LOCKLEVEL_OFF;
  sBreakDeadTimeConfig.DeadTime = 85;
  sBreakDeadTimeConfig.BreakState = TIM_BREAK_DISABLE;
  sBreakDeadTimeConfig.BreakPolarity = TIM_BREAKPOLARITY_HIGH;
  sBreakDeadTimeConfig.BreakFilter = 0;
  sBreakDeadTimeConfig.BreakAFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.Break2State = TIM_BREAK2_DISABLE;
  sBreakDeadTimeConfig.Break2Polarity = TIM_BREAK2POLARITY_HIGH;
  sBreakDeadTimeConfig.Break2Filter = 0;
  sBreakDeadTimeConfig.Break2AFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.AutomaticOutput = TIM_AUTOMATICOUTPUT_ENABLE;
  if (HAL_TIMEx_ConfigBreakDeadTime(&htim1, &sBreakDeadTimeConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM1_Init 2 */

  /* USER CODE END TIM1_Init 2 */
  HAL_TIM_MspPostInit(&htim1);

}

/**
  * @brief TIM8 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM8_Init(void)
{

  /* USER CODE BEGIN TIM8_Init 0 */

  /* USER CODE END TIM8_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};
  TIM_BreakDeadTimeConfigTypeDef sBreakDeadTimeConfig = {0};

  /* USER CODE BEGIN TIM8_Init 1 */

  /* USER CODE END TIM8_Init 1 */
  htim8.Instance = TIM8;
  htim8.Init.Prescaler = 0;
  htim8.Init.CounterMode = TIM_COUNTERMODE_CENTERALIGNED1;
  htim8.Init.Period = 4166;
  htim8.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim8.Init.RepetitionCounter = 1;
  htim8.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&htim8) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim8, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim8) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterOutputTrigger2 = TIM_TRGO2_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim8, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
  sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  if (HAL_TIM_PWM_ConfigChannel(&htim8, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim8, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim8, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_ConfigChannel(&htim8, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
  {
    Error_Handler();
  }
  sBreakDeadTimeConfig.OffStateRunMode = TIM_OSSR_DISABLE;
  sBreakDeadTimeConfig.OffStateIDLEMode = TIM_OSSI_DISABLE;
  sBreakDeadTimeConfig.LockLevel = TIM_LOCKLEVEL_OFF;
  sBreakDeadTimeConfig.DeadTime = 0;
  sBreakDeadTimeConfig.BreakState = TIM_BREAK_DISABLE;
  sBreakDeadTimeConfig.BreakPolarity = TIM_BREAKPOLARITY_HIGH;
  sBreakDeadTimeConfig.BreakFilter = 0;
  sBreakDeadTimeConfig.BreakAFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.Break2State = TIM_BREAK2_DISABLE;
  sBreakDeadTimeConfig.Break2Polarity = TIM_BREAK2POLARITY_HIGH;
  sBreakDeadTimeConfig.Break2Filter = 0;
  sBreakDeadTimeConfig.Break2AFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.AutomaticOutput = TIM_AUTOMATICOUTPUT_DISABLE;
  if (HAL_TIMEx_ConfigBreakDeadTime(&htim8, &sBreakDeadTimeConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM8_Init 2 */

  /* USER CODE END TIM8_Init 2 */
  HAL_TIM_MspPostInit(&htim8);

}

/**
  * @brief USART3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART3_UART_Init(void)
{

  /* USER CODE BEGIN USART3_Init 0 */

  /* USER CODE END USART3_Init 0 */

  /* USER CODE BEGIN USART3_Init 1 */

  /* USER CODE END USART3_Init 1 */
  huart3.Instance = USART3;
  huart3.Init.BaudRate = 9600;
  huart3.Init.WordLength = UART_WORDLENGTH_8B;
  huart3.Init.StopBits = UART_STOPBITS_1;
  huart3.Init.Parity = UART_PARITY_NONE;
  huart3.Init.Mode = UART_MODE_TX_RX;
  huart3.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart3.Init.OverSampling = UART_OVERSAMPLING_16;
  huart3.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart3.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  huart3.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&huart3, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&huart3, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART3_Init 2 */

  /* USER CODE END USART3_Init 2 */

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMAMUX1_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Channel1_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel1_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
  /* DMA1_Channel2_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel2_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel2_IRQn);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pins : LPUART1_TX_Pin LPUART1_RX_Pin */
  GPIO_InitStruct.Pin = LPUART1_TX_Pin|LPUART1_RX_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF12_LPUART1;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : GRID_DETECT_Pin */
  GPIO_InitStruct.Pin = GRID_DETECT_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GRID_DETECT_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
void Update_And_Send_Telemetry(void) {
    // 1. Read live filtered physical values from sensors.c
    float v_dc1_volts   = Sensors_Get_Buck_Voltage_Volts();
    float i_batt_amps   = Sensors_Get_Buck_Current_Amps();
    float v_dc2_volts   = Sensors_Get_Boost_Voltage_Volts();
    float enc_temp_c    = 25.0f;
    Sensors_Get_Enclosure_Temp_C(&enc_temp_c);

    // 2. Populate primary measurements (mV, mA, tenths of deg C)
    borto_data[DC1].voltage           = (uint16_t)(v_dc1_volts > 0.0f ? (v_dc1_volts * 1000.0f) : 0.0f);
    borto_data[BATTERY].voltage       = borto_data[DC1].voltage;
    borto_data[BATTERY].current       = (int16_t)(i_batt_amps * 1000.0f);
    borto_data[DC2].voltage           = (uint16_t)(v_dc2_volts > 0.0f ? (v_dc2_volts * 1000.0f) : 0.0f);
    borto_data[ENCLOSURE].temperature = (uint16_t)(enc_temp_c > 0.0f ? (enc_temp_c * 10.0f) : 0.0f);

    // 3. Compute live PWM duty cycles in tenths of a percent (0 - 1000)
    // Verify TIM_CHANNEL_1 vs TIM_CHANNEL_2 matches your buck_converter.c / boost_converter.c
    uint32_t tim1_arr = __HAL_TIM_GET_AUTORELOAD(&htim1);
    if (tim1_arr > 0) {
        borto_data[DC1].duty_cycle = (uint16_t)((__HAL_TIM_GET_COMPARE(&htim1, TIM_CHANNEL_1) * 1000U) / tim1_arr);
        borto_data[DC2].duty_cycle = (uint16_t)((__HAL_TIM_GET_COMPARE(&htim1, TIM_CHANNEL_2) * 1000U) / tim1_arr);
    }

    // Inverter SPWM: report 500 (50.0% active) when TIM8 main output (MOE) is enabled, else 0
    borto_data[INVERTER].duty_cycle = (htim8.Instance->BDTR & TIM_BDTR_MOE) ? 500 : 0;

    // 4. Send each of the 5 locations to the Raspberry Pi over USART3
    for (int loc = DC1; loc <= ENCLOSURE; loc++) {
        send_data_to_pi(&huart3, uart_tx_buf, sizeof(uart_tx_buf), &borto_data[loc]);
    }
}

static void set_all_status(Status_t new_status) {
    for (int i = 0; i <= ENCLOSURE; i++) {
        borto_data[i].status = new_status;
    }
}

void System_State_Machine(void) {
    static SystemState_t prev_state = STATE_SHUTDOWN;
    static uint8_t load_stage_running = 0;

    grid_detected = Sensors_Is_Grid_Detected();

    uint8_t state_changed = (system_state != prev_state);
    prev_state = system_state;

    switch (system_state) {

        case STATE_STANDBY:
            if (state_changed) {
                Buck_Stop();
                Boost_Stop();
                Inverter_Stop();
                load_stage_running = 0;
                set_all_status(STANDBY);
            }
            break;

        case STATE_CHARGING:
            if (state_changed) {
                // Start Buck to charge battery + feed the 24V bus
                Buck_PI_Init();
                Buck_Start();

                // Start Boost + Inverter to power the AC load (if not already running)
                if (!load_stage_running) {
                    Boost_PI_Init();
                    Boost_Start();
                    Inverter_Start();
                    load_stage_running = 1;
                }
                set_all_status(CHARGING);
            }
            // Auto-failover to battery-only discharging if grid drops
            if (!grid_detected) {
                Buck_Stop();
                system_state = STATE_DISCHARGING;
            }
            break;

        case STATE_DISCHARGING:
            if (state_changed) {
                // Stop Buck, but leave Boost + Inverter running seamlessly
                Buck_Stop();

                if (!load_stage_running) {
                    Boost_PI_Init();
                    Boost_Start();
                    Inverter_Start();
                    load_stage_running = 1;
                }
                set_all_status(DISCHARGING);
            }
            break;

        case STATE_CHARGED:
            if (state_changed) {
                // Battery full: stop Buck, keep powering load from battery/bus
                // (or stop Boost/Inverter too if you want CHARGED to be idle)
                Buck_Stop();
                set_all_status(CHARGED);
            }
            break;

        case STATE_ERROR:
            if (state_changed) {
                Buck_Stop();
                Boost_Stop();
                Inverter_Stop();
                load_stage_running = 0;
                set_all_status(STATUS_ERROR);
            }
            break;

        case STATE_SHUTDOWN:
        default:
            if (state_changed) {
                Buck_Stop();
                Boost_Stop();
                Inverter_Stop();
                load_stage_running = 0;
                set_all_status(STANDBY);
            }
            break;
    }
}



// Executes parsed command from the Raspberry Pi and updates borto_data / system_state
void process_pi_command(BORTOCommand_t *cmd) {
  if (cmd == NULL) return;

  switch (cmd->cmd_type) {
    case CMD_SET_PARAM:
      // cmd->target is Location_t (0=DC1, 1=BATTERY, 2=DC2, 3=INVERTER, 4=ENCLOSURE)
      if (cmd->target <= ENCLOSURE) {
        borto_data[cmd->target].setpoint      = cmd->setpoint;
        borto_data[cmd->target].sensor_slope  = cmd->sensor_slope;
        borto_data[cmd->target].sensor_offset = cmd->sensor_offset;
      }
      break;

    case CMD_SET_MODE:
      // Ignore mode changes if the system is latched in error or shutdown
      if (system_state == STATE_ERROR || system_state == STATE_SHUTDOWN) break;

      current_operating_mode = (OperatingMode_t)cmd->target;
      if (current_operating_mode == MODE_STANDBY) {
        system_state = STATE_STANDBY;
      } else if (current_operating_mode == MODE_CHARGE) {
        system_state = STATE_CHARGING;
      } else if (current_operating_mode == MODE_DISCHARGE) {
        system_state = STATE_DISCHARGING;
      }
      break;

    case CMD_SYS_ACTION:
      // cmd->target is SysAction_t (0=CLEAR_FAULT, 1=REBOOT_MCU, 2=SHUTDOWN)
      switch (cmd->target) {
        case SYS_CLEAR_FAULT:
          system_shutdown_latched = 0;
          for (int i = 0; i <= ENCLOSURE; i++) {
            borto_data[i].error = NO_ERROR;
          }
          system_state = STATE_STANDBY;
          break;

        case SYS_REBOOT_MCU:
          NVIC_SystemReset();
          break;

        case SYS_SHUTDOWN:
          system_shutdown_latched = 1;
          system_state = STATE_SHUTDOWN;
          break;

        default:
          break;
      }
      break;

    default:
      break;
  }
}

// UART RX Complete Interrupt Callback
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
  if (huart->Instance == USART3) { // Check if the interrupt is from USART3
	  if (uart_rx_byte == '\n') {
	        memcpy(uart_cmd_ready_buf, uart_rx_working_buf, uart_rx_idx);
	        uart_cmd_ready_buf[uart_rx_idx] = '\0';
	        pi_cmd_ready = 1;
	        uart_rx_idx = 0;
	      } else if (uart_rx_byte != '\r') { // Ignore carriage return
      if (uart_rx_idx < RX_BUFFER_SIZE - 1) { // Prevent buffer overflow
        uart_rx_working_buf[uart_rx_idx++] = uart_rx_byte; // Store received byte
      }
    }
    HAL_UART_Receive_IT(huart, &uart_rx_byte, 1); // Restart UART RX interrupt
  }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart) {
  if (huart->Instance == USART3) {
    // Handle UART error (e.g., framing error, noise error, overrun error)
    // For now, we can just reset the UART receive process
    uart_rx_idx = 0; // Reset index
    pi_cmd_ready = 0; // Clear command ready flag
    HAL_UART_Receive_IT(huart, &uart_rx_byte, 1); // Restart UART RX interrupt
  }
}

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
