#include "include.h"

// Tasmota Node registry
std::map<String, tasmotaNode> clientRegistry;

void updateClientRegistry()
{
    // Resolve the IPs of the stations connected to our access point via the DHCP server.
    wifi_sta_list_t wifi_sta_list;
    esp_netif_pair_mac_ip_t pairs[ESP_WIFI_MAX_CONN_NUM];
    memset(&wifi_sta_list, 0, sizeof(wifi_sta_list));
    esp_wifi_ap_get_sta_list(&wifi_sta_list);

    int count = wifi_sta_list.num;
    for (int i = 0; i < count; i++)
        memcpy(pairs[i].mac, wifi_sta_list.sta[i].mac, 6);
    esp_netif_dhcps_get_clients_by_mac(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), count, pairs);

    for (int k = 0; k < count; k++)
    {
        const esp_netif_pair_mac_ip_t &station = pairs[k];
        String mac = "";
        for (int i = 0; i < 6; i++)
        {
            char hex[3];
            sprintf(hex, "%02X", station.mac[i]);
            mac += hex;
        }
        if (mac != "000000000000")
        {
            char ipBuf[16];
            esp_ip4addr_ntoa(&station.ip, ipBuf, sizeof(ipBuf));
            String ip = ipBuf;

            xSemaphoreTake(registryLock, portMAX_DELAY);
            if (clientRegistry.find(mac) == clientRegistry.end())
            {
                Serial.printf("Adding node %s (IP: %s) to registry\n", mac.c_str(), ip.c_str());
                String hostname = "http://" + ip;
                clientRegistry[mac] = {hostname, ip, hostname};
            }
            xSemaphoreGive(registryLock);
        }
    }
}
