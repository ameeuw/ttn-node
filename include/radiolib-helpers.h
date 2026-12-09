#ifndef RADIOLIB_HELPERS_H_
#define RADIOLIB_HELPERS_H_

#include "include.h"

#ifdef USE_RTC
extern RTC_DS1307 rtc;
#endif // USE_RTC

// uplinkQueue:   producers (MQTT/GPS parsers) -> LoRaWAN task (radiolib-node.cpp)
// downlinkQueue: LoRaWAN task -> handleDownlinkMsgTask
// Items are `linkMessage *`; the consumer frees both the message and its data.
extern QueueHandle_t uplinkQueue;
extern QueueHandle_t downlinkQueue;

extern TaskHandle_t HandleDownlinkMsgTask;

extern CircularBuffer lastUplinks;
extern CircularBuffer lastDownlinks;

void initHelperTasks(void);
void handleDownlinkMsgTask(void *parameter);
// Called by the LoRaWAN task after an uplink was sent: history + MQTT.
void reportUplink(const linkMessage *msg);

extern PicoMQTT::Server mqtt;

#endif // RADIOLIB_HELPERS_H_
