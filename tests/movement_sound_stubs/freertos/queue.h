#pragma once

#include "FreeRTOS.h"

typedef struct test_queue *QueueHandle_t;

QueueHandle_t xQueueCreate(unsigned size, unsigned item_size);
BaseType_t xQueuePeek(QueueHandle_t queue, void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait);
BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t wait);
unsigned uxQueueSpacesAvailable(QueueHandle_t queue);
void vQueueDelete(QueueHandle_t queue);
