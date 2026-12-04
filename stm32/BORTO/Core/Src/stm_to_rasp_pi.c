/*  stm_to_rasp_pi.c
 *  Created on: Nov 8, 2026
 *  Author: Jaden
 *  Description: This file contains functions for sending data from the STM32 to the Raspberry Pi
 */
#include "stm_to_rasp_pi.h"

int validate_data(BORTOData_t *data) {
    if (data->status == STATUS_ERROR && data->error == NO_ERROR) {
        return 1;
    }
    if (data->status != STATUS_ERROR && data->error != NO_ERROR) {
        return 2;
    }

    switch (data->location) {
        case DC1:
        case DC2:
            if (data->voltage > 50000) return 7;
            break;
        case BATTERY:
            if (data->current > 5000 || data->current < -5000) return 8;
            break;
        case ENCLOSURE:
            break;
        case INVERTER:
            if (data->duty_cycle > 1000) return 10;
            break;
        default:
            return 6;
    }
    return 0;
}

int send_data_to_pi(UART_HandleTypeDef *huart, char *buffer, uint16_t buffer_size, BORTOData_t *data) {
    /*This function will first parse the data struct to ensure it is in the correct format, then send it over UART to the Raspberry Pi. The message format will be a comma-separated string with a newline at the end. The strings "ne" and "ee" will indicate the start and end of a new entry.
    */
    int valid_data = validate_data(data);
    if (valid_data != 0) return valid_data; // Return the error code from validate_data if data is invalid

    
    uint16_t uart_message_length;
    uart_message_length = snprintf(buffer, buffer_size, "ne%d,%d,%d,%d,%d,%d,%d,%d,%d,%dee\r\n",
        data->location,
        data->status,
        data->error,
        data->voltage,
        data->current,
        data->temperature,
        data->duty_cycle,
        data->setpoint,
        data->sensor_slope,
        data->sensor_offset
    );
    HAL_UART_Transmit(huart, (uint8_t *)buffer, uart_message_length, HAL_MAX_DELAY);
    return 0; // Return 0 for success
}

int parse_command_from_pi(const char *rx_buffer, BORTOCommand_t *cmd_out) {
    if (rx_buffer == NULL || cmd_out == NULL) return 1;

    const char *start = strstr(rx_buffer, "nc");
    const char *end = strstr(rx_buffer, "ec");
    if (start == NULL || end == NULL || end <= start) {
        return 2; // Invalid framing
    }

    int type_tmp = 0, target_tmp = 0, v1_tmp = 0, v2_tmp = 0, v3_tmp = 0;
    int matched = sscanf(start + 2, "%d,%d,%d,%d,%d", &type_tmp, &target_tmp, &v1_tmp, &v2_tmp, &v3_tmp);
    if (matched != 5) {
        return 3; // Expected 5 comma-separated integers
    }

    cmd_out->cmd_type      = (CommandType_t)type_tmp;
    cmd_out->target        = (uint8_t)target_tmp;
    cmd_out->setpoint      = (uint16_t)(v1_tmp < 0 ? 0 : v1_tmp);
    cmd_out->sensor_slope  = (int16_t)v2_tmp;
    cmd_out->sensor_offset = (int16_t)v3_tmp;

    return 0; // Valid command packet
}
