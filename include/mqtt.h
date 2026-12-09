#ifndef MQTT_H_
#define MQTT_H_

#include "include.h"

// MQTT broker on the device (TCP 1883, WebSocket 8080). With authentication enabled
// (Settings), clients must log in with the same user/password as the web UI.
//
// Published by the device (<prefix> = Settings > MQTT, default "ludwig"):
//   <prefix>/status/lora|gps|system|tasks|registry   same documents as GET /api/status/...
//   <prefix>/lora/event                          {uptimeMs, time, event, state}
//   <prefix>/lora/uplink, <prefix>/lora/downlink {fPort, bytes[], uptimeMs, time}
//   cmnd/<tasmota-topic>/time                    UTC epoch to registered Tasmota nodes
// Subscribed:
//   stat/+/STATUS8                Tasmota sensor data -> uplinks
//   tasmota/discovery/+/config    Tasmota registry

template <typename T>
extern void handlePayloadAndQueueUplink(const char *payload);

class NodeMqttServer : public PicoMQTT::Server
{
public:
    using PicoMQTT::Server::Server;

protected:
    PicoMQTT::ConnectReturnCode auth(const char *client_id, const char *username, const char *password) override;
    // PicoMQTT keeps no retained messages: publish the status right away so that a new
    // client (e.g. the web UI's MQTT explorer) sees something without waiting.
    void on_connected(const char *client_id) override;
};
// Set by on_connected, handled by the status task.
extern volatile bool statusRequested;
extern NodeMqttServer mqtt;

extern CircularBuffer lastUplinks;
extern CircularBuffer lastDownlinks;

extern TaskHandle_t MqttTask;
// Publish to "<prefix>/<subtopic>".
void mqttPublish(const char *subtopic, const String &message);
void publishStatusMessage();
void publishLinkMessage(const char *subtopic, const linkMessage *msg, time_t time);

void mqttTask(void *);
// clientRegistry (http-helpers.cpp) and tasmotaRegistry are guarded by registryLock.
extern std::map<String, tasmotaNode> tasmotaRegistry;
extern SemaphoreHandle_t registryLock;

void initMqtt();
void handleMqttUplink(const char *topic, const char *payload);
void updateNodeTime();

#endif
