#include "radiolib-helpers.h"

QueueHandle_t uplinkQueue = xQueueCreate(10, sizeof(struct linkMessage *));
TaskHandle_t HandleDownlinkMsgTask = NULL;

void initHelperTasks(void)
{
    xTaskCreatePinnedToCore(
        handleDownlinkMsgTask,  /* Task function. */
        "Handle Downlink Task", /* String with name of task. */
        10000,                  /* Stack size in bytes. */
        NULL,                   /* Parameter passed as input of the task */
        2,                      /* Priority of the task. */
        &HandleDownlinkMsgTask, /* Task handle. */
        1                       /* Pinned CPU core. */
    );
}

String publishLinkMessage(const char *topic, const linkMessage *pMessage)
{
    DynamicJsonDocument doc(1024);
    doc["fport"] = pMessage->fport;
    doc["length"] = pMessage->length;
    JsonArray data = doc.createNestedArray("data");
    for (uint8_t i = 0; i < (uint8_t)pMessage->length; i++)
    {
        data.add(pMessage->data[i]);
    }
    String message;
    serializeJson(doc, message);
    mqtt.publish(topic, message);
    return message;
}

void reportUplink(const linkMessage *msg)
{
    lastUplinks.add(*msg);
    const char *topic = "ludwig/lora/uplink";
    String message = publishLinkMessage(topic, msg);
    Serial.printf("Published message in topic '%s': %s\n", topic, message.c_str());
}

void handleDownlinkMsgTask(void *parameter)
{
    struct linkMessage *prxdownlinkMessage;

    const uint8_t cmdPort = 100;
    const uint8_t resetCmd = 0xC0;
    const uint8_t setTimeCmd = 0xC1;

    while (true)
    {
        // Pend on new message in queue and forward it to the corresponding handler
        if (xQueueReceive(downlinkQueue, &(prxdownlinkMessage), portMAX_DELAY))
        {
            Serial.println("Received downlinkQueue");
            Serial.printf("fport: %d; length: %d\n", prxdownlinkMessage->fport, prxdownlinkMessage->length);
            Serial.print("payload: ");
            for (uint8_t i = 0; i < (uint8_t)prxdownlinkMessage->length; i++)
            {
                Serial.printf("%02X ", prxdownlinkMessage->data[i]);
            }
            Serial.println();

            const char *topic = "ludwig/lora/downlink";
            String message = publishLinkMessage(topic, prxdownlinkMessage);
            Serial.printf("Published message in topic '%s': %s\n", topic, message.c_str());

            if (prxdownlinkMessage->fport == cmdPort && prxdownlinkMessage->length == 1 && prxdownlinkMessage->data[0] == resetCmd)
            {
                Serial.println("Reset cmd received.");
            }
            else if (prxdownlinkMessage->fport == cmdPort && prxdownlinkMessage->length == 5 && prxdownlinkMessage->data[0] == setTimeCmd)
            {
                uint32_t unixtime = prxdownlinkMessage->data[1] | (uint32_t)prxdownlinkMessage->data[2] << 8 | (uint32_t)prxdownlinkMessage->data[3] << 16 | (uint32_t)prxdownlinkMessage->data[4] << 24;
                Serial.printf("Setting RTC to unix time: %lu\n", (unsigned long)unixtime);
#ifdef USE_RTC
                rtc.adjust(unixtime);
#else
                setTime(unixtime);
#endif
            }
            lastDownlinks.add(*prxdownlinkMessage); // copies the data
            vPortFree(prxdownlinkMessage->data);
            vPortFree(prxdownlinkMessage);
        }
    }
}
