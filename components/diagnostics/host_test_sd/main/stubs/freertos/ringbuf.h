#pragma once

#include <freertos/FreeRTOS.h>

struct FakeRingbuf;
using RingbufHandle_t = FakeRingbuf*;

enum RingbufferType_t {
  RINGBUF_TYPE_NOSPLIT,
};

RingbufHandle_t xRingbufferCreate(std::size_t size, RingbufferType_t type);
BaseType_t xRingbufferSendAcquire(RingbufHandle_t ring, void** item, std::size_t size, TickType_t timeout);
BaseType_t xRingbufferSendComplete(RingbufHandle_t ring, void* item);
BaseType_t xRingbufferSend(RingbufHandle_t ring, const void* data, std::size_t size, TickType_t timeout);
void* xRingbufferReceive(RingbufHandle_t ring, std::size_t* size, TickType_t timeout);
void vRingbufferReturnItem(RingbufHandle_t ring, void* item);
void vRingbufferGetInfo(RingbufHandle_t ring, UBaseType_t* free, UBaseType_t* read, UBaseType_t* write, UBaseType_t* acquire, UBaseType_t* itemsWaiting);
