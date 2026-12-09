#include "esp_ota_ops.h"
#include "mqtt.h"

TaskHandle_t MqttTask;

::WiFiServer tcpServer(1883);
::WiFiServer websocketServer(8080);
PicoWebsocket::Server<::WiFiServer> mqttWebsocket(websocketServer);
PicoMQTT::Server mqtt(tcpServer, mqttWebsocket);

// Tasmota Node registry
std::map<String, tasmotaNode> tasmotaRegistry;

CircularBuffer lastUplinks;
CircularBuffer lastDownlinks;

void handleMqttUplink(const char *topic, const char *payload);
void discoveryCallback(const char *topic, const char *payload);

void initMqtt()
{
    // Subscribe to a topic and attach a callback
    mqtt.subscribe("stat/+/STATUS8", handleMqttUplink);
    mqtt.subscribe("tasmota/discovery/+/config", discoveryCallback);
    mqtt.begin();

    xTaskCreatePinnedToCore(
        mqttTask,    /* Task function. */
        "MQTT Task", /* String with name of task. */
        10000,       /* Stack size in words. */
        NULL,        /* Parameter passed as input of the task */
        1,           /* Priority of the task. */
        &MqttTask,   /* Task handle. */
        1            /* Pinned CPU core. */
    );
}

void handleMqttUplink(const char *topic, const char *payload)
{
    String nodeName = mqtt.get_topic_element(topic, 1);
    Serial.printf("topic: '%s'\npayload: %s\nnodeName: %s\n", topic, payload, nodeName);

    if (nodeName == "TRACER")
    {
        handlePayloadAndQueueUplink<tracerStruct>(payload);
    }
    else if (nodeName == "CO2")
    {
        handlePayloadAndQueueUplink<co2Struct>(payload);
    }
    else if (nodeName == "COOLBOX")
    {
        handlePayloadAndQueueUplink<tracerStruct>(payload);
    }
    else
    {
        Serial.println("No parseable data in payload.");
    }
}

void discoveryCallback(const char *topic, const char *payload)
{
    String mac = mqtt.get_topic_element(topic, 2);
    Serial.printf("Received config in topic '%s' (nodeMac = '%s'): %s\n", topic, mac.c_str(), payload);

    if (tasmotaRegistry.find(mac.c_str()) != tasmotaRegistry.end())
    {
        Serial.println("Found node");
    }
    else
    {
        Serial.println("Adding node");
        DynamicJsonDocument doc(1024);
        deserializeJson(doc, payload);
        String hostname = doc["hn"];
        String ip = doc["ip"];
        String topic = doc["t"];
        tasmotaNode node = {hostname, ip, topic};
        tasmotaRegistry[mac.c_str()] = node;
    }
}

void mqttTask(void *parameter)
{
    const TickType_t xDelay = 10 / portTICK_PERIOD_MS;
    while (true)
    {
        mqtt.loop();
        vTaskDelay(xDelay);
    }
}

void updateNodeTime()
{
    for (auto const &pair : tasmotaRegistry)
    {
        String topic = "cmnd/" + pair.second.topic + "/time";
        Serial.printf("Publishing time to %s\n", topic.c_str());
        mqtt.publish(topic, String(now()));
    }
}

void getLoraStatusJson(DynamicJsonDocument &doc)
{
    doc["time"] = now();
    // Lora Stats
    LoraStats st = getLoraStats();
    doc["lora"]["up"] = st.fCntUp;
    doc["lora"]["down"] = st.fCntDown;
    doc["lora"]["joined"] = st.joined;
    doc["lora"]["devAddr"] = String(st.devAddr, HEX);
    doc["lora"]["dataRate"] = st.dataRate;
    doc["lora"]["lastState"] = st.lastState;
    doc["lora"]["joinAttempts"] = st.joinAttempts;
    doc["lora"]["rssi"] = st.lastRssi;
    doc["lora"]["snr"] = st.lastSnr;
    doc["lora"]["lastUplinkMs"] = st.lastUplinkMs;
    doc["lora"]["uptimeMs"] = millis();
    getLoraEventsJson(doc["lora"].createNestedArray("events"));

    for (auto queue : {uplinkQueue, downlinkQueue})
    {
        String queueName = queue == uplinkQueue ? "uplink" : "downlink";

        doc["lora"][queueName]["waiting"] = uxQueueMessagesWaiting(queue);
        struct linkMessage *nextLink;
        if (xQueuePeek(queue, &(nextLink), 0) == pdTRUE)
        {
            doc["lora"][queueName]["next"]["fPort"] = nextLink->fport;
            doc["lora"][queueName]["next"]["length"] = nextLink->length;
            JsonArray data = doc["lora"][queueName]["next"].createNestedArray("bytes");
            for (uint8_t i = 0; i < (uint8_t)nextLink->length; i++)
            {
                data.add(nextLink->data[i]);
            }
        }
    }
}

void getSystemStatusJson(DynamicJsonDocument &doc)
{
    doc["time"] = now();
    // System stats
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    doc["system"]["features"]["psram"] = chip_info.features & CHIP_FEATURE_EMB_PSRAM;
    doc["system"]["features"]["wifi"] = chip_info.features & CHIP_FEATURE_WIFI_BGN;
    doc["system"]["features"]["bt"] = chip_info.features & CHIP_FEATURE_BT;
    doc["system"]["features"]["ble"] = chip_info.features & CHIP_FEATURE_BLE;

    doc["system"]["cores"] = chip_info.cores;
    doc["system"]["model"] = chip_info.model;

    // Size of the partition the app runs from (getFreeSketchSpace() is the *other* OTA slot).
    const esp_partition_t *app = esp_ota_get_running_partition();
    doc["system"]["program"]["size"] = app ? app->size : 0;
    doc["system"]["program"]["used"] = ESP.getSketchSize();

    doc["system"]["fs"]["size"] = LittleFS.totalBytes();
    doc["system"]["fs"]["used"] = LittleFS.usedBytes();

    doc["system"]["flash"]["size"] = ESP.getFlashChipSize();
    doc["system"]["flash"]["speed"] = ESP.getFlashChipSpeed();
    doc["system"]["flash"]["used"] = LittleFS.usedBytes() + ESP.getSketchSize();

    // Internal RAM only (esp_get_free_heap_size() would add PSRAM to the free value).
    doc["system"]["heap"]["size"] = ESP.getHeapSize();
    doc["system"]["heap"]["free"] = ESP.getFreeHeap();
    doc["system"]["heap"]["minFree"] = ESP.getMinFreeHeap();
    doc["system"]["psram"]["size"] = ESP.getPsramSize();
    doc["system"]["psram"]["free"] = ESP.getFreePsram();

    doc["system"]["wakeUpReason"] = esp_sleep_get_wakeup_cause();
    doc["system"]["resetReason"] = esp_reset_reason();

    doc["system"]["wifi"]["mac"] = WiFi.macAddress();
    doc["system"]["wifi"]["channel"] = WiFi.channel();
    doc["system"]["wifi"]["apIp"] = WiFi.softAPIP().toString();
    doc["system"]["wifi"]["apClients"] = WiFi.softAPgetStationNum();
    doc["system"]["wifi"]["staConnected"] = WiFi.status() == WL_CONNECTED;
    if (WiFi.status() == WL_CONNECTED)
    {
        doc["system"]["wifi"]["ip"] = WiFi.localIP().toString();
        doc["system"]["wifi"]["rssi"] = WiFi.RSSI();
    }
    doc["system"]["uptimeMs"] = millis();

    doc["system"]["freq"]["cpu"] = getCpuFrequencyMhz();
    doc["system"]["freq"]["xtal"] = getXtalFrequencyMhz();
    doc["system"]["freq"]["abp"] = getApbFrequency();
}

void getRegistryStatusJson(DynamicJsonDocument &doc)
{
    doc["time"] = now();
    // Tasmota Node registry
    for (auto const &pair : tasmotaRegistry)
    {
        doc["registry"]["tasmota"][pair.first.c_str()]["hostname"] = pair.second.hostname;
        doc["registry"]["tasmota"][pair.first.c_str()]["ip"] = pair.second.ip;
        doc["registry"]["tasmota"][pair.first.c_str()]["topic"] = pair.second.topic;
    }
    // Wifi Client registry
    for (auto const &pair : clientRegistry)
    {
        doc["registry"]["client"][pair.first.c_str()]["hostname"] = pair.second.hostname;
        doc["registry"]["client"][pair.first.c_str()]["ip"] = pair.second.ip;
        doc["registry"]["client"][pair.first.c_str()]["topic"] = pair.second.topic;
    }
}

void getTaskStatusJson(DynamicJsonDocument &doc)
{
    doc["time"] = now();
    for (auto task : {MqttTask, RadioLibTask, HandleDownlinkMsgTask})
    {
        if (task == NULL)
            continue; // e.g. LoRaWAN disabled (BOARD_DEV or radio init failed)
        String name = pcTaskGetTaskName(task);
        doc["tasks"][name]["stack"] = uxTaskGetStackHighWaterMark(task);
        doc["tasks"][name]["name"] = name;
        doc["tasks"][name]["priority"] = uxTaskPriorityGet(task);
    }
}

void getStatusJson(DynamicJsonDocument &doc)
{
    // volatile UBaseType_t uxArraySize, x;
    // uint32_t ulTotalRunTime, ulStatsAsPercentage;

    // uxArraySize = uxTaskGetNumberOfTasks();
    // TaskStatus_t *pxTaskStatusArray = (TaskStatus_t *)pvPortMalloc(uxArraySize * sizeof(TaskStatus_t));

    // uxArraySize = uxTaskGetSystemState(pxTaskStatusArray,
    //                                    uxArraySize,
    //                                    &ulTotalRunTime);
    // ulTotalRunTime /= 100UL;

    // for (uint16_t i = 0; i < uxArraySize; i++)
    // {
    //     TaskStatus_t xTaskStatus = pxTaskStatusArray[i];
    //     ulStatsAsPercentage = xTaskStatus.ulRunTimeCounter / ulTotalRunTime;
    //     doc["tasks"][xTaskStatus.pcTaskName]["name"] = xTaskStatus.pcTaskName;
    //     doc["tasks"][xTaskStatus.pcTaskName]["priority"] = xTaskStatus.uxCurrentPriority;
    //     doc["tasks"][xTaskStatus.pcTaskName]["stack"] = xTaskStatus.usStackHighWaterMark;
    //     doc["tasks"][xTaskStatus.pcTaskName]["cpu"] = ulStatsAsPercentage;
    // }
    // vPortFree(pxTaskStatusArray);

    getTaskStatusJson(doc);
    getLoraStatusJson(doc);
    getSystemStatusJson(doc);
    getRegistryStatusJson(doc);
}

void publishStatusMessage()
{
    String topic, message;
    DynamicJsonDocument doc(2048);

    topic = "ludwig/lora/status";
    doc.clear();
    getLoraStatusJson(doc);
    message.clear();
    serializeJson(doc, message);
    mqtt.publish(topic, message);

    topic = "ludwig/task/status";
    doc.clear();
    getTaskStatusJson(doc);
    message.clear();
    serializeJson(doc, message);
    mqtt.publish(topic, message);

    topic = "ludwig/system/status";
    doc.clear();
    getSystemStatusJson(doc);
    message.clear();
    serializeJson(doc, message);
    mqtt.publish(topic, message);

    topic = "ludwig/registry/status";
    doc.clear();
    getRegistryStatusJson(doc);
    message.clear();
    serializeJson(doc, message);
    mqtt.publish(topic, message);
}