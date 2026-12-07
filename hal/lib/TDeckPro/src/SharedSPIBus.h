#pragma once
// The T-Deck Pro's e-ink panel, LoRa radio and SD card share one SPI bus. Any task that talks
// to one of them holds a SharedSPILock for the length of the transaction. The lock is
// recursive, so code holding it may call other code that takes it again.

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

bool initializeSharedSPIBus();

// Longest wait for, and longest hold of, the lock since boot (microseconds), for tuning.
struct SharedSPIStats { uint32_t maxWaitUs; uint32_t maxHoldUs; };
SharedSPIStats sharedSPIStats();

class SharedSPILock {
public:
    explicit SharedSPILock(TickType_t timeout = portMAX_DELAY);
    ~SharedSPILock();

    SharedSPILock(const SharedSPILock&) = delete;
    SharedSPILock& operator=(const SharedSPILock&) = delete;

    bool locked() const { return _locked; }

private:
    bool _locked = false;
    uint32_t _startUs = 0;
};
