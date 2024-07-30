/*
 * Copyright (c) 2023-2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <aidl/android/hardware/wifi/WifiStatusCode.h>
#include <android-base/logging.h>
#include <someip_common_def.h>
#include <utils/Log.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "wifi_api.h"
#include "wifi_rpc_common.h"
#include "wifi_service_someip_def.h"
#include "wifi_status_util.h"

using aidl::android::hardware::wifi::createWifiStatus;
using aidl::android::hardware::wifi::WifiRpc;
using aidl::android::hardware::wifi::WifiStatusCode;
using qti::hal::rpc::Someip;
using qti::hal::rpc::SomeipCallback;
using qti::hal::rpc::SomeipClient;
using qti::hal::rpc::SomeipContext;
using qti::hal::rpc::SomeipMessage;

typedef std::function<void(uint8_t*, size_t)> EventDataHandler;

static std::shared_ptr<SomeipClient> client;

static std::vector<uint16_t> events;
static std::map<uint16_t, EventDataHandler> event_handler_map;

static std::shared_ptr<WifiRpc> iwifi_rpc;

static bool isEnableVerboseLog = false;

static void print_someip_info(uint16_t methodID,  uint8_t* data,  size_t length)
{
    ALOGD("Send SOME/IP message methodID: 0x%0x, payload length: %d", methodID, length);
}

static void handleWifiEventSubsystemRestart(uint8_t *data, size_t length)
{
    WifiStatusCode param;
    if (WifiParseOnSubsystemRestartInd(data, length, param)) {
        for (const auto& callback : iwifi_rpc->getEventCallbacks()) {
             ALOGD("Attempting to invoke onSubsystemRestart callback");
            if (!callback->onSubsystemRestart(param).isOk())
                ALOGE("Failed to invoke onSubsystemRestart callback");
            else
                ALOGD("Succeeded to invoke onSubsystemRestart callback");
        }
    } else {
         ALOGE("%s: message parse failure", __func__);
    }
}

static void handleWifiChipEventRaidoModeChange(uint8_t *data, size_t length)
{
    vector<IWifiChipEventCallback::RadioModeInfo> param;
    if (WifiChipParseOnRadioModeChangeInd(data, length, param)) {
        auto chips = iwifi_rpc->getChips();
        for (std::shared_ptr<WifiChipRpc> chip : chips) {
             if (!chip.get()) continue;
             for (const auto& callback : chip->getEventCallbacks()) {
                  if (!callback->onRadioModeChange(param).isOk()) {
                      ALOGE("Failed to invoke onRadioModeChange callback");
                  }
              }
         }
    } else {
        ALOGE("%s: message parse failure", __func__);
    }
}

static void handleWifiStaIfaceEventOnBackgroundFullScanResult(uint8_t *data, size_t length)
{
    OnBackgroundFullScanResultIndStaIfaceParam param;
    int32_t staInstanceId = CONVERT_INT32_FROM_VECTOR(data, length-4);
    if (WifiStaIfaceParseOnBackgroundFullScanResultInd(data, length-4, param)) {
        auto chips = iwifi_rpc->getChips();
        for (std::shared_ptr<WifiChipRpc> chip : chips) {
             if (!chip.get()) continue;
             auto staIfaces = chip->getStaIfacesPointer();
             for (std::shared_ptr<WifiStaIfaceRpc> staIface : staIfaces) {
                  if (staIface->getStaInstanceId() == staInstanceId) {  //find the instanceId matched staIface pointer
                      for (const auto& callback : staIface->getEventCallbacks()) {
                           if (!callback->onBackgroundFullScanResult(param.cmdId, param.bucketsScanned, param.result).isOk()) {
                               ALOGE("Failed to invoke onBackgroundFullScanResult callback");
                           }
                      }
                  }
              }
        }
    } else {
        ALOGE("%s: message parse failure", __func__);
    }
}

static void handleWifiStaIfaceEventOnBackgroundScanFailure(uint8_t *data, size_t length)
{
    int32_t param;
    int32_t staInstanceId = CONVERT_INT32_FROM_VECTOR(data, length-4);
    if (WifiStaIfaceParseOnBackgroundScanFailureInd(data, length-4, param)) {
        auto chips = iwifi_rpc->getChips();
        for (std::shared_ptr<WifiChipRpc> chip : chips) {
             if (!chip.get()) continue;
             auto staIfaces = chip->getStaIfacesPointer();
             for (std::shared_ptr<WifiStaIfaceRpc> staIface : staIfaces) {
                  if (staIface->getStaInstanceId() == staInstanceId) {  //find the instanceId matched staIface pointer
                      for (const auto& callback : staIface->getEventCallbacks()) {
                           if (!callback->onBackgroundScanFailure(param).isOk()) {
                                   ALOGE("Failed to invoke onBackgroundScanFailure callback");
                           }
                       }
                   }
              }
         }
    } else {
        ALOGE("%s: message parse failure", __func__);
    }
}

static void handleWifiStaIfaceEventOnBackgroundScanResults(uint8_t *data, size_t length)
{
    OnBackgroundScanResultsIndStaIfaceParam param;
    int32_t staInstanceId = CONVERT_INT32_FROM_VECTOR(data, length-4);
    if (WifiStaIfaceParseOnBackgroundScanResultsInd(data, length-4, param)) {
        auto chips = iwifi_rpc->getChips();
        for (std::shared_ptr<WifiChipRpc> chip : chips) {
             if (!chip.get()) continue;
             auto staIfaces = chip->getStaIfacesPointer();
             for (std::shared_ptr<WifiStaIfaceRpc> staIface : staIfaces) {
                  if (staIface->getStaInstanceId() == staInstanceId) {  //find the instanceId matched staIface pointer
                      for (const auto& callback : staIface->getEventCallbacks()) {
                           if (!callback->onBackgroundScanResults(param.cmdId, param.scanDatas).isOk()) {
                               ALOGE("Failed to invoke onBackgroundScanResults callback");
                           }
                      }
                   }
             }
        }
    } else {
        ALOGE("%s: message parse failure", __func__);
    }
}

static void handleWifiStaIfaceEventOnRssiThresholdBreached(uint8_t *data, size_t length)
{
    OnRssiThresholdBreachedIndStaIfaceParam param;
    int32_t staInstanceId = CONVERT_INT32_FROM_VECTOR(data, length-4);
    if (WifiStaIfaceParseOnRssiThresholdBreachedInd(data, length-4, param)) {
        auto chips = iwifi_rpc->getChips();
        for (std::shared_ptr<WifiChipRpc> chip : chips) {
             if (!chip.get()) continue;
             auto staIfaces = chip->getStaIfacesPointer();
             for (std::shared_ptr<WifiStaIfaceRpc> staIface : staIfaces) {
                  if (staIface->getStaInstanceId() == staInstanceId) {  //find the instanceId matched staIface pointer
                      for (const auto& callback : staIface->getEventCallbacks()) {
                           if (!callback->onRssiThresholdBreached(param.cmdId, param.currBssid, param.currRssi).isOk()) {
                               ALOGE("Failed to invoke onRssiThresholdBreached callback");
                           }
                      }
                   }
             }
        }
    } else {
        ALOGE("%s: message parse failure", __func__);
    }
}

static void WifiHalRpcInitEventHandler()
{
    events.clear();
    event_handler_map.clear();

    events.push_back(WIFI_ON_SUBSYSTEM_RESTART_IND);
    event_handler_map[WIFI_ON_SUBSYSTEM_RESTART_IND] =
        &handleWifiEventSubsystemRestart;

    events.push_back(WIFI_CHIP_ON_RADIO_MODE_CHANGE_IND);
    event_handler_map[WIFI_CHIP_ON_RADIO_MODE_CHANGE_IND] =
        &handleWifiChipEventRaidoModeChange;

    events.push_back(WIFI_STA_IFACE_ON_BACKGROUND_FULL_SCAN_RESULT_IND);
    event_handler_map[WIFI_STA_IFACE_ON_BACKGROUND_FULL_SCAN_RESULT_IND] =
        &handleWifiStaIfaceEventOnBackgroundFullScanResult;

    events.push_back(WIFI_STA_IFACE_ON_BACKGROUND_SCAN_FAILURE_IND);
    event_handler_map[WIFI_STA_IFACE_ON_BACKGROUND_SCAN_FAILURE_IND] =
        &handleWifiStaIfaceEventOnBackgroundScanFailure;

    events.push_back(WIFI_STA_IFACE_ON_BACKGROUND_SCAN_RESULTS_IND);
    event_handler_map[WIFI_STA_IFACE_ON_BACKGROUND_SCAN_RESULTS_IND] =
        &handleWifiStaIfaceEventOnBackgroundScanResults;

    events.push_back(WIFI_STA_IFACE_ON_RSSI_THRESHOLD_BREACHED_IND);
    event_handler_map[WIFI_STA_IFACE_ON_RSSI_THRESHOLD_BREACHED_IND] =
        &handleWifiStaIfaceEventOnRssiThresholdBreached;
}

static void WifiHalRpcAvailabilityHandler(int32_t service_id,
    int32_t instance_id, bool available)
{
    ALOGI("RPC service [%04x:%04x] %s.", service_id, instance_id,
        available ? "available" : "unavailable");

    if (!available)
        LOG(FATAL) << "SOMEIP connection lost";
}

static void WifiHalRpcEventHandler(std::shared_ptr<SomeipMessage> event)
{
    EventDataHandler handler = nullptr;
    uint16_t methodId = event->getMethodId();
    auto item = event_handler_map.find(methodId);
    if (item != event_handler_map.end())
        handler = item->second;
    if (!handler) {
        ALOGE("Received unsupported event 0x%x", methodId);
        return;
    }

    ALOGD("Received rpc event 0x%x", methodId);

    handler(event->getData(), event->getLength());
}

static void WifiHalRpcMessageHandler(std::shared_ptr<SomeipMessage> message)
{
    if (!message)
        return;

    if (message->isEvent())
        WifiHalRpcEventHandler(message);
}

static std::shared_ptr<SomeipMessage> WifiHalRpcSendRequestAndWaitReply(
    uint16_t method_id, const std::vector<uint8_t>& payload)
{
    if (!client)
        return nullptr;

    auto request = std::make_shared<SomeipMessage>(
        SomeipMessage::createRequest(WIFI_HAL_SERVICE_ID, WIFI_INSTANCE_ID,
            method_id, payload, true));
    return client->sendRequestAndWaitForReply(request);
}

ndk::ScopedAStatus WifiParam2NdkStatus(HalStatusParam& param)
{
    if (param.status == 0)
        return ndk::ScopedAStatus::ok();

    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
        param.status, param.info.c_str());
}

std::shared_ptr<BnWifi> createWifiRpc()
{
    if (iwifi_rpc) {
        ALOGI("Wifi hal rpc already started");
        return iwifi_rpc;
    }

    WifiHalRpcInitEventHandler();

    SomeipCallback callback(&WifiHalRpcAvailabilityHandler,
        &WifiHalRpcMessageHandler);
    SomeipContext context(WIFI_HAL_SERVICE_ID, WIFI_INSTANCE_ID,
        WIFI_EVENTGROUP_ID, events);

    Someip::setup(callback);
    client = std::make_shared<SomeipClient>(WIFI_CLIENT_APP_NAME, context);
    if (!client || !client->start(true)) {
        ALOGE("Wifi hal someip client start fail");
        Someip::destroy();
        return nullptr;
    }

    iwifi_rpc = ndk::SharedRefBase::make<WifiRpc>();

    return iwifi_rpc;
}

void wifiRpcDeinit()
{
    if (client) {
        client->stop();
        client->deinit();
        client.reset();
        Someip::destroy();
    }

    events.clear();
    event_handler_map.clear();
}

bool isWifiSomeIPConnectionAvailable()
{
    return client ? client->isServiceAvailable() : false;
}

ndk::ScopedAStatus SomeipMsgTransportWithReplyStatus(uint16_t type, vector<uint8_t>& payload)
{
    if (isEnableVerboseLog)
        print_someip_info(type, payload.data(), payload.size());

    auto resp = WifiHalRpcSendRequestAndWaitReply(type, payload);
    if (!resp)
        return createWifiStatus(WifiStatusCode::ERROR_UNKNOWN,
            "no someip response message received");

    HalStatusParam param;
    if (!WifiParseHalStatus(resp->getData(), resp->getLength(), param))
        return createWifiStatus(WifiStatusCode::ERROR_INVALID_ARGS,
            "invalid someip response status");

    return WifiParam2NdkStatus(param);
}

std::shared_ptr<SomeipMessage> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload)
{
    if (isEnableVerboseLog)
        print_someip_info(type, payload.data(), payload.size());

    auto resp = WifiHalRpcSendRequestAndWaitReply(type, payload);
    if (!resp)
        ALOGE("no someip response message %04x received", type);

    return resp;
}
