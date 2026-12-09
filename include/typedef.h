#ifndef typedef_h
#define typedef_h

// Payload structs

struct telemetry
{
    float temp;
    float hum;
    float voltage;
    float current;
    float power;
    uint16_t counter;
    uint32_t t;
    static constexpr uint8_t fport = 11;
};

struct tracerStruct
{
    float batteryTemperature;
    float batterySoc;
    float batteryVoltage;
    float batteryCurrent;
    float pvVoltage;
    float pvCurrent;
    float pvPower;
    float loadVoltage;
    float loadCurrent;
    float loadPower;
    float consumptionDay;
    float consumptionSum;
    float productionSum;
    float batteryMaxVoltage;
    int32_t t;
    uint16_t counter;
    static constexpr uint8_t fport = 12;
};

struct meterStruct
{
    float batteryVoltage;
    float loadPower;
    float consumptionSum;
    int32_t t;
    uint16_t counter;
    static constexpr uint8_t fport = 13;
};

struct co2Struct
{
    uint16_t co2;
    uint16_t illuminance;
    int32_t t;
    uint16_t counter;
    static constexpr uint8_t fport = 14;
};

struct gpsStruct
{
    double latitude;
    double longitude;
    double altitude;
    double speed;
    int32_t t;
    uint16_t counter;
    static constexpr uint8_t fport = 15;
};

struct coolboxStruct
{
    float inflowTemperature;
    float outflowTemperature;
    uint16_t flowCounter;
    uint16_t tec1Current;
    uint16_t tec2Current;
    float waterTemperature;
    float airTemperature;
    float humidity;
    int32_t t;
    uint16_t counter;
    static constexpr uint8_t fport = 16;
};

// Message queue stucts

typedef struct linkMessage
{
    uint8_t fport;
    uint8_t *data;
    uint8_t length;
} linkMessage;

typedef struct mqttMessage
{
    String topic;
    String payload;
} mqttMessage;

typedef struct tasmotaNode
{
    String hostname;
    String ip;
    String topic;
} tasmotaNode;

// Last `capacity` link messages (copies). Written by the LoRaWAN/downlink tasks, read by
// the web server task, hence the mutex.
class CircularBuffer
{
private:
    static const int capacity = 10;
    linkMessage buffer[capacity] = {};
    uint32_t stamp[capacity] = {}; // millis() when added
    time_t utc[capacity] = {};     // UTC when added, 0 = clock not set
    int head = 0;
    int tail = 0;
    bool full = false;
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();

    int sizeUnlocked() const
    {
        if (full)
            return capacity;
        return tail >= head ? tail - head : capacity + tail - head;
    }

public:
    void add(const linkMessage &message, time_t utcNow)
    {
        uint8_t *copy = (uint8_t *)pvPortMalloc(message.length ? message.length : 1);
        if (copy == NULL)
            return;
        memcpy(copy, message.data, message.length);

        xSemaphoreTake(lock, portMAX_DELAY);
        vPortFree(buffer[tail].data); // free the entry being overwritten
        buffer[tail].fport = message.fport;
        buffer[tail].length = message.length;
        buffer[tail].data = copy;
        stamp[tail] = millis();
        utc[tail] = utcNow;
        tail = (tail + 1) % capacity;
        if (full)
            head = (head + 1) % capacity;
        full = full || tail == head;
        xSemaphoreGive(lock);
    }

    // Oldest first. `fn(JsonObject, fPort, data, length, uptimeMs, time)` writes one item
    // (status.cpp linkMessageJson), keeping REST and MQTT in the same shape.
    template <typename F>
    void toJson(JsonArray out, F fn)
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        int count = sizeUnlocked();
        for (int i = 0; i < count; i++)
        {
            int index = (head + i) % capacity;
            fn(out.createNestedObject(), buffer[index].fport, buffer[index].data, buffer[index].length, stamp[index], utc[index]);
        }
        xSemaphoreGive(lock);
    }

    int size()
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        int n = sizeUnlocked();
        xSemaphoreGive(lock);
        return n;
    }
};

#endif
