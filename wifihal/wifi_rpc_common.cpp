/*
 * Copyright (c) 2023-2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <aidl/android/hardware/wifi/WifiStatusCode.h>
#include <android/binder_process.h>
#include <android/binder_manager.h>
#include <android-base/logging.h>
#include <someip_common_def.h>
#include <utils/Log.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "wifi_api.h"
#include "wifi_rpc.h"
#include "wifi_rpc_common.h"
#include "someip_vlan_cfg.h"
#include "wifi_service_someip_def.h"
#include "wifi_status_util.h"

using aidl::android::hardware::wifi::createWifiStatus;
using aidl::android::hardware::wifi::WifiRpc;
using aidl::android::hardware::wifi::WifiStatusCode;
using qti::hal::rpc::Someip;
using qti::hal::rpc::SomeipCallback;
using qti::hal::rpc::SomeipClient;
using qti::hal::rpc::SomeipContext;

#define WIFI_MESSAGE_PAYLOAD_HEADER_SIZE 4

typedef std::function<void(uint8_t*, size_t)> EventDataHandler;

static std::shared_ptr<SomeipClient> client;

static std::vector<uint16_t> events;
static std::map<uint16_t, EventDataHandler> event_handler_map;

static std::shared_ptr<WifiRpc> iwifi_rpc;

static bool isEnableVerboseLog = false;

static uint16_t instance_id;

static void print_someip_info(uint16_t methodID,  uint8_t* data,  size_t length)
{
    LOG(DEBUG) << "Send SOME/IP message methodID: 0x" << std::hex << methodID
        <<  " payload length: 0x"<< std::hex  << length;
}

template <typename ProtoFuncT, typename... Args>
static bool WifiParseEventPayload(uint8_t* data, size_t length,
    ProtoFuncT&& protoFunc, uint16_t& chipId, uint16_t& ifaceId, Args&&... args)
{
    if (!data || length < WIFI_MESSAGE_PAYLOAD_HEADER_SIZE) {
        LOG(ERROR) << "rpc event: invalid payload length " << length;
        return false;
    }

    chipId = (uint16_t)data[0] | (((uint16_t)data[1]) << 8);
    ifaceId = ((uint16_t)data[2]) | (((uint16_t)data[3]) << 8);

    return (*protoFunc)(data + WIFI_MESSAGE_PAYLOAD_HEADER_SIZE,
        length - WIFI_MESSAGE_PAYLOAD_HEADER_SIZE, std::forward<Args>(args)...);
}

static std::shared_ptr<WifiChipRpc> WifiGetChip(int32_t chipId)
{
    auto chips = iwifi_rpc->getChips();
    for (std::shared_ptr<WifiChipRpc> chip : chips) {
        int32_t chipRpcId;
        if (chip && chip->getId(&chipRpcId).isOk())
            if (chipRpcId == chipId)
                return chip;
    }

    return nullptr;
}

static std::shared_ptr<WifiStaIfaceRpc> WifiGetStaIface(int32_t chipId,
    int32_t ifaceId)
{
    auto chip = WifiGetChip(chipId);
    if (chip) {
        auto staIfaces = chip->getStaIfacesPointer();
        for (std::shared_ptr<WifiStaIfaceRpc> staIface : staIfaces) {
            if (staIface->getStaInstanceId() == ifaceId)
                return staIface;
        }
    }

    return nullptr;
}

static void handleWifiEventSubsystemRestart(uint8_t *data, size_t length)
{
    uint16_t chipId, ifaceId;
    WifiStatusCode param;
    if (WifiParseEventPayload(data, length, &WifiParseOnSubsystemRestartInd,
        chipId, ifaceId, param)) {
        for (const auto& callback : iwifi_rpc->getEventCallbacks()) {
            LOG(INFO) << "Attempting to invoke onSubsystemRestart callback";
            if (!callback->onSubsystemRestart(param).isOk())
                LOG(ERROR) << "Failed to invoke onSubsystemRestart callback";
            else
                LOG(INFO) << "Succeeded to invoke onSubsystemRestart callback";
        }
    } else {
        LOG(ERROR) << "handleWifiEventSubsystemRestart: message parse failure";
    }
}

static void handleWifiChipEventRaidoModeChange(uint8_t *data, size_t length)
{
    uint16_t chipId, ifaceId;
    vector<IWifiChipEventCallback::RadioModeInfo> param;
    if (WifiParseEventPayload(data, length, &WifiChipParseOnRadioModeChangeInd,
        chipId, ifaceId, param)) {
        std::shared_ptr<WifiChipRpc> chip = WifiGetChip(chipId);
        if (chip) {
            for (const auto& callback : chip->getEventCallbacks()) {
                if (!callback->onRadioModeChange(param).isOk()) {
                    LOG(ERROR) << "Failed to invoke onRadioModeChange callback";
                }
            }
        }
    } else {
        LOG(ERROR) << "handleWifiChipEventRaidoModeChange: message parse failure";
    }
}

static void handleWifiStaIfaceEventOnBackgroundFullScanResult(uint8_t *data,
    size_t length)
{
    uint16_t chipId, ifaceId;
    OnBackgroundFullScanResultIndStaIfaceParam param;
    if (WifiParseEventPayload(data, length,
        &WifiStaIfaceParseOnBackgroundFullScanResultInd,
        chipId, ifaceId, param)) {
        auto staIface = WifiGetStaIface(chipId, ifaceId);
        if (staIface) {
            for (const auto& callback : staIface->getEventCallbacks()) {
                if (!callback->onBackgroundFullScanResult(param.cmdId,
                    param.bucketsScanned, param.result).isOk()) {
                    LOG(ERROR) << "Invoke onBackgroundFullScanResult callback fail";
                }
            }
        }
    } else {
        LOG(ERROR) << "handleWifiStaIfaceEventOnBackgroundFullScanResult: message parse failure";
    }
}

static void handleWifiStaIfaceEventOnBackgroundScanFailure(uint8_t *data,
    size_t length)
{
    int32_t param;
    uint16_t chipId, ifaceId;
    if (WifiParseEventPayload(data, length,
        &WifiStaIfaceParseOnBackgroundScanFailureInd, chipId, ifaceId, param)) {
        auto staIface = WifiGetStaIface(chipId, ifaceId);
        if (staIface) {
            for (const auto& callback : staIface->getEventCallbacks()) {
                if (!callback->onBackgroundScanFailure(param).isOk()) {
                    LOG(ERROR) << "Failed to invoke onBackgroundScanFailure callback";
                }
            }
        }
    } else {
        LOG(ERROR) << "handleWifiStaIfaceEventOnBackgroundScanFailure: message parse failure";
    }
}

static void handleWifiStaIfaceEventOnBackgroundScanResults(uint8_t *data,
    size_t length)
{
    uint16_t chipId, ifaceId;
    OnBackgroundScanResultsIndStaIfaceParam param;
    if (WifiParseEventPayload(data, length,
        &WifiStaIfaceParseOnBackgroundScanResultsInd, chipId, ifaceId, param)) {
        auto staIface = WifiGetStaIface(chipId, ifaceId);
        if (staIface) {
            for (const auto& callback : staIface->getEventCallbacks()) {
                if (!callback->onBackgroundScanResults(param.cmdId,
                    param.scanDatas).isOk()) {
                    LOG(ERROR) << "Failed to invoke onBackgroundScanResults callback";
                }
            }
        }
    } else {
        LOG(ERROR) << ": message parse failure";
    }
}

static void handleWifiStaIfaceEventOnRssiThresholdBreached(uint8_t *data,
    size_t length)
{
    uint16_t chipId, ifaceId;
    OnRssiThresholdBreachedIndStaIfaceParam param;
    if (WifiParseEventPayload(data, length,
        &WifiStaIfaceParseOnRssiThresholdBreachedInd, chipId, ifaceId, param)) {
        auto staIface = WifiGetStaIface(chipId, ifaceId);
        if (staIface) {
            for (const auto& callback : staIface->getEventCallbacks()) {
                if (!callback->onRssiThresholdBreached(param.cmdId,
                    param.currBssid, param.currRssi).isOk()) {
                    LOG(ERROR) << "Failed to invoke onRssiThresholdBreached callback";
                }
            }
        }
    } else {
        LOG(ERROR) << "handleWifiStaIfaceEventOnRssiThresholdBreached: message parse failure";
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

static bool createAndRegisterAidlService() {
    iwifi_rpc = ndk::SharedRefBase::make<WifiRpc>();
    if (!iwifi_rpc)
        return false;

    LOG(INFO) << "Add Wifi HAL RPC service";
    std::string instance =
        std::string() + aidl::android::hardware::wifi::WifiRpc::descriptor + "/default";

    //To do: need to consider register lazy service in android.hardware.wifi-service-lazy
    if (AServiceManager_addService(
        iwifi_rpc->asBinder().get(), instance.c_str()) != STATUS_OK) {
        return false;
     }

     return true;
}

static void WifiHalRpcAvailabilityHandler(int32_t service_id,
    int32_t instance_id, bool available)
{
    LOG(INFO) << "RPC service ["  << std::hex << service_id
        << "." << instance_id << "] is " <<
        (available ? "available" : "unavailable");

    if (available) {
        if (!createAndRegisterAidlService())
            LOG(ERROR) << "Fail to register wifi HAL";
    } else {
        //Note: Here unavailable means available -> unavailable.
        //If the initial state is unavailable, it will not go here
        if (client) {
            client->stop();
            client->deinit();
            client.reset();
            Someip::destroy();
        }
        LOG(FATAL) << "SOMEIP connection lost";
    }
}

static void WifiHalRpcEventHandler(std::shared_ptr<SomeipMessage> event)
{
    EventDataHandler handler = nullptr;
    uint16_t methodId = event->getMethodId();
    auto item = event_handler_map.find(methodId);
    if (item != event_handler_map.end())
        handler = item->second;
    if (!handler) {
        LOG(ERROR) << "Received unsupported event 0x" << std::hex <<  methodId;
        return;
    }

    LOG(DEBUG) << "Received rpc event 0x" << std::hex <<  methodId;

    handler(event->getData(), event->getLength());
}

static void WifiHalRpcMessageHandler(std::shared_ptr<SomeipMessage> message)
{
    if (!message)
        return;

    if (message->isEvent())
        WifiHalRpcEventHandler(message);
}

ndk::ScopedAStatus WifiParam2NdkStatus(HalStatusParam& param)
{
    if (param.status == 0)
        return ndk::ScopedAStatus::ok();

    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
        param.status, param.info.c_str());
}

static uint16_t getSomeipInstanceId()
{
#ifdef WIFI_RPC_CEM
        return WIFI_INSTANCE_ID_CEM;
#else
        return WIFI_INSTANCE_ID_DEFAULT;
#endif
}

static std::string getSomeipAppName()
{
#ifdef WIFI_RPC_CEM
        return WIFI_CEM_CLIENT_APP_NAME;
#else
        return WIFI_CLIENT_APP_NAME;
#endif
}

bool wifiRpcServiceStart()
{
    //VLAN creation depends on ethernet interface exist
    if (waitForEthInfExists()) {
        createVlanInf(kSomeIpMsgIfName, kSomeIpMsgVlanId);
    } else {
        LOG(ERROR) << "fail to create VLAN interface "
            << kSomeIpMsgIfName << " for SOME/IP message";
    }

    WifiHalRpcInitEventHandler();

    instance_id = getSomeipInstanceId();

    SomeipCallback callback(&WifiHalRpcAvailabilityHandler,
        &WifiHalRpcMessageHandler);
    SomeipContext context(WIFI_HAL_SERVICE_ID, instance_id,
        WIFI_EVENTGROUP_ID, events);

    Someip::setup(callback);
    client = std::make_shared<SomeipClient>(getSomeipAppName(), context);

    if (!client || !client->start(true)) {
        LOG(ERROR) << "Wifi hal someip client start fail";
        Someip::destroy();
        return false;
    }

    return true;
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

WifiRpcRequest::WifiRpcRequest(uint16_t chipId, uint16_t ifaceId, bool reliable)
    : chipId_(chipId), ifaceId_(ifaceId), reliable_(reliable) {}

std::shared_ptr<SomeipMessage> WifiRpcRequest::CreateRequest(uint16_t methodId,
    const std::vector<uint8_t>& data)
{
    auto request = std::make_shared<SomeipMessage>(
        SomeipMessage::createRequest(WIFI_HAL_SERVICE_ID, instance_id,
            methodId, std::vector<uint8_t>(), reliable_));
    if (!request) {
        LOG(ERROR) << "Fail to create request message with method id 0x "
            << std::hex << methodId;
        return nullptr;
    }

    auto payload = request->createPayload(
        WIFI_MESSAGE_PAYLOAD_HEADER_SIZE + data.size());
    payload.push_back((uint8_t)(chipId_ & 0xff));
    payload.push_back((uint8_t)((chipId_ >> 8) & 0xff));
    payload.push_back((uint8_t)(ifaceId_ & 0xff));
    payload.push_back((uint8_t)((ifaceId_ >> 8) & 0xff));
    if (data.size())
        payload.insert(payload.end(), data.begin(), data.end());
    request->setPayload(payload);

    return request;
}

std::shared_ptr<SomeipMessage> WifiRpcRequest::SomeipMsgTransportWithReplyMsg(
    uint16_t method_id, const std::vector<uint8_t>& data, uint32_t timeout)
{
    if (!client)
        return nullptr;

    auto request = CreateRequest(method_id, data);
    if (!request)
        return nullptr;

    if (isEnableVerboseLog)
        print_someip_info(method_id, request->getData(), request->getLength());

    auto response = client->sendRequestAndWaitForReply(request, timeout);
    if (!response)
        LOG(ERROR) << "no someip response message 0x" << std::hex
            << request->getMethodId() << " received";

    return response;
}

ndk::ScopedAStatus WifiRpcRequest::SomeipMsgTransportWithReplyStatus(
    uint16_t method_id, const std::vector<uint8_t>& data, uint32_t timeout)
{
    auto response = SomeipMsgTransportWithReplyMsg(method_id, data, timeout);
    if (!response)
        return createWifiStatus(WifiStatusCode::ERROR_UNKNOWN,
            "no someip response message received");

    HalStatusParam param;
    if (!WifiParseHalStatus(response->getData(), response->getLength(), param))
        return createWifiStatus(WifiStatusCode::ERROR_INVALID_ARGS,
            "invalid someip response status");

    return WifiParam2NdkStatus(param);
}
