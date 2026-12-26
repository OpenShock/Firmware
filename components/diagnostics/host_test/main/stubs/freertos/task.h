#pragma once

#include <freertos/FreeRTOS.h>

using TaskHandle_t   = void*;
using TaskFunction_t = void (*)(void*);

void vTaskDelay(TickType_t ticks);
uint32_t ulTaskNotifyTakeIndexed(UBaseType_t index, BaseType_t clear, TickType_t timeout);
void xTaskNotifyGiveIndexed(TaskHandle_t task, UBaseType_t index);
