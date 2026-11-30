#pragma once

#include <freertos/stream_buffer.h>

typedef StaticStreamBuffer_t StaticMessageBuffer_t;
typedef StreamBufferHandle_t MessageBufferHandle_t;

MessageBufferHandle_t xMessageBufferCreateStatic(size_t xBufferSizeBytes,
                                                 uint8_t* pucMessageBufferStorageArea,
                                                 StaticMessageBuffer_t* pxStaticMessageBuffer);
void vMessageBufferDelete(MessageBufferHandle_t xMessageBuffer);
BaseType_t xMessageBufferIsFull(MessageBufferHandle_t xMessageBuffer);
size_t xMessageBufferSpacesAvailable(MessageBufferHandle_t xMessageBuffer);
size_t xMessageBufferSend(MessageBufferHandle_t xMessageBuffer, const void* pvTxData,
                          size_t xDataLengthBytes, TickType_t xTicksToWait);
size_t xMessageBufferReceive(MessageBufferHandle_t xMessageBuffer, void* pvRxData,
                             size_t xBufferLengthBytes, TickType_t xTicksToWait);
