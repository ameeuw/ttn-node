/*******************************************************************************
 *
 *  File:          lorawan-keys_example.h
 *
 *  Function:      Example for lorawan-keys.h (RadioLib format).
 *
 *  Important      ██ DO NOT EDIT THIS EXAMPLE FILE (see instructions below) ██
 *
 *  Description:   All values are written exactly as the TTN console shows them
 *                 (msb first). EUIs are 64-bit integers, keys are byte lists.
 *
 *                 ██ Migrating from the LMIC-node key file ██
 *                 LMIC used OTAA_APPEUI / OTAA_DEVEUI as *lsb* byte arrays. RadioLib
 *                 needs them msb as uint64_t: copy the values from the TTN console
 *                 again (toggle "msb"), don't just rename the macros.
 *
 *                 For security reasons all files in the keyfiles folder (except file
 *                 lorawan-keys_example.h) are excluded from the Git(Hub) repository.
 *
 *  Instructions:  1. Copy this file to keyfiles/lorawan-keys.h
 *                 2. Fill in the values for your device.
 *
 *  TTN device settings that match this firmware:
 *                 - Frequency plan EU_863_870_TTN, Regional Parameters RP001 1.1 rev A
 *                   (or 1.0.3 rev A for LoRaWAN 1.0.x)
 *                 - The firmware persists DevNonces in flash. If you erase the flash
 *                   (or move the keys to a new board), reset the device's used
 *                   DevNonces in TTN (or enable "Resets join nonces").
 *
 ******************************************************************************/

#pragma once

#ifndef LORAWAN_KEYS_H_
#define LORAWAN_KEYS_H_

// Optional: If DEVICEID is defined it will be used instead of the default defined in the BSF.
// #define DEVICEID "<deviceid>"

// Optional: password of the device's WiFi access point (min. 8 characters).
// Without it the access point is open.
// #define WIFI_PASSWORD "<password>"

// -----------------------------------------------------------------------------
// OTAA (default)
// -----------------------------------------------------------------------------

// JoinEUI (formerly AppEUI), msb. All zeros is fine for TTN.
#define LORAWAN_JOIN_EUI 0x0000000000000000ULL

// DevEUI, msb
#define LORAWAN_DEV_EUI 0x0000000000000000ULL

// AppKey, msb
#define LORAWAN_APP_KEY 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00

// NwkKey, msb. ONLY for LoRaWAN 1.1 devices; leave undefined for LoRaWAN 1.0.x.
// #define LORAWAN_NWK_KEY 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00

// -----------------------------------------------------------------------------
// ABP (only with -D ABP_ACTIVATION, LoRaWAN 1.0.x)
// -----------------------------------------------------------------------------

// Optional: If ABP_DEVICEID is defined it will be used for ABP instead of the default defined in the BSF.
// #define ABP_DEVICEID "<deviceid>"

// Device address (uint32_t), must start with 0x
#define ABP_DEVADDR 0x00000000

// Network Session Key, msb
#define ABP_NWKSKEY 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00

// Application Session Key, msb
#define ABP_APPSKEY 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00

#endif // LORAWAN_KEYS_H_
