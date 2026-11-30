#pragma once

#include <freertos/types.h>

typedef void (*TaskFunction_t)(void* arg);
struct tskTaskControlBlock;
typedef struct tskTaskControlBlock* TaskHandle_t;

BaseType_t xTaskCreate(TaskFunction_t pxTaskCode, const char* const pcName,
                       const uint32_t ulStackDepth, void* const pvParameters,
                       UBaseType_t uxPriority, TaskHandle_t* const pxCreatedTask);
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t pxTaskCode, const char* const pcName,
                                   const uint32_t ulStackDepth, void* const pvParameters,
                                   UBaseType_t uxPriority, TaskHandle_t* const pxCreatedTask,
                                   BaseType_t xCoreID);
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t pxTaskCode, const char* const pcName,
                                           const uint32_t ulStackDepth, void* const pvParameters,
                                           UBaseType_t uxPriority,
                                           TaskHandle_t* const pxCreatedTask, BaseType_t xCoreID,
                                           UBaseType_t uxMemoryCaps);
BaseType_t xTaskNotifyGive(TaskHandle_t xTaskToNotify);
uint32_t ulTaskNotifyTake(BaseType_t xClearCountOnExit, TickType_t xTicksToWait);
void vTaskDelete(TaskHandle_t xTaskToDelete);
void vTaskDelay(const TickType_t xTicksToDelay);
