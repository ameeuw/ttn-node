#include "mqtt.h"
#include "config.h"
#include "status.h"

TaskHandle_t MqttTask;

::WiFiServer tcpServer(1883);
::WiFiServer websocketServer(8080);
PicoWebsocket::Server<::WiFiServer> mqttWebsocket(websocketServer);
NodeMqttServer mqtt(tcpServer, mqttWebsocket);

// Tasmota Node registry
std::map<String, tasmotaNode> tasmotaRegistry;
SemaphoreHandle_t registryLock = xSemaphoreCreateMutex();

PicoMQTT::ConnectReturnCode NodeMqttServer::auth(const char *client_id, const char *username, const char *password)
{
    if (checkCredentials(username, password))
        return PicoMQTT::CRC_ACCEPTED;
    Serial.printf("MQTT: rejected client '%s' (bad credentials)\n", client_id ? client_id : "");
    return PicoMQTT::CRC_BAD_USERNAME_OR_PASSWORD;
}

volatile bool statusRequested = false;

void NodeMqttServer::on_connected(const char *client_id)
{
    statusRequested = true;
}

void mqttPublish(const char *subtopic, const String &message)
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    String topic = nodeConfig.mqttPrefix + "/" + subtopic;
    xSemaphoreGive(configLock);
    mqtt.publish(topic, message);
}

void publishLinkMessage(const char *subtopic, const linkMessage *msg, time_t time)
{
    DynamicJsonDocument doc(1024);
    linkMessageJson(doc.to<JsonObject>(), msg->fport, msg->data, msg->length, millis(), time);
    String message;
    serializeJson(doc, message);
    mqttPublish(subtopic, message);
}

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

    DynamicJsonDocument doc(1024);
    deserializeJson(doc, payload);
    tasmotaNode node = {doc["hn"].as<String>(), doc["ip"].as<String>(), doc["t"].as<String>()};
    xSemaphoreTake(registryLock, portMAX_DELAY);
    bool known = tasmotaRegistry.find(mac) != tasmotaRegistry.end();
    tasmotaRegistry[mac] = node; // refresh (IP may have changed)
    xSemaphoreGive(registryLock);
    Serial.println(known ? "Updated node" : "Added node");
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
    if (!deviceTimeValid())
        return; // don't push 1970 to the nodes
    std::vector<String> topics;
    xSemaphoreTake(registryLock, portMAX_DELAY);
    for (auto const &pair : tasmotaRegistry)
        topics.push_back("cmnd/" + pair.second.topic + "/time");
    xSemaphoreGive(registryLock);
    for (auto const &topic : topics)
    {
        Serial.printf("Publishing time to %s\n", topic.c_str());
        mqtt.publish(topic, String((uint32_t)now())); // UTC epoch
    }
}

void publishStatusMessage()
{
    DynamicJsonDocument doc(6144);
    String message;
    struct Part
    {
        const char *topic;
        void (*fill)(DynamicJsonDocument &);
    };
    static const Part parts[] = {
        {"status/lora", [](DynamicJsonDocument &d) { addEnvelope(d.to<JsonObject>()); loraStatusJson(d.createNestedObject("lora")); }},
        {"status/gps", [](DynamicJsonDocument &d) { JsonObject o = d.to<JsonObject>(); addEnvelope(o); gpsStatusJson(o); }},
        {"status/power", [](DynamicJsonDocument &d) { JsonObject o = d.to<JsonObject>(); addEnvelope(o); powerStatusJson(o); }},
        {"status/system", [](DynamicJsonDocument &d) { addEnvelope(d.to<JsonObject>()); systemStatusJson(d.createNestedObject("system")); }},
        {"status/tasks", [](DynamicJsonDocument &d) { addEnvelope(d.to<JsonObject>()); tasksStatusJson(d.createNestedArray("tasks")); }},
        {"status/registry", [](DynamicJsonDocument &d) { addEnvelope(d.to<JsonObject>()); registryStatusJson(d.createNestedObject("registry")); }},
    };
    for (const Part &part : parts)
    {
        doc.clear();
        part.fill(doc);
        message.clear();
        serializeJson(doc, message);
        mqttPublish(part.topic, message);
    }
}

