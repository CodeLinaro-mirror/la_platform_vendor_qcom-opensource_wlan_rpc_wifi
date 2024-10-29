/*
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <aidl/vendor/qti/hardware/wifi/qtiwifi/QtiWifiStatusCode.h>
#include <android-base/logging.h>
#include <someip_common_def.h>
#include <utils/Log.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <android/binder_process.h>
#include <android/binder_manager.h>

#include "qtiwifi_rpc_common.h"
#include "qtiwifi_service_someip_def.h"

using aidl::vendor::qti::hardware::wifi::qtiwifi::QtiWifiStatusCode;
using qti::hal::rpc::Someip;
using qti::hal::rpc::SomeipCallback;
using qti::hal::rpc::SomeipClient;
using qti::hal::rpc::SomeipContext;
using qti::hal::rpc::SomeipMessage;

typedef std::function<void(uint8_t*, size_t)> EventDataHandler;

static std::shared_ptr<SomeipClient> client;
static std::shared_ptr<QtiWifiRpc> iQtiWifi;
static std::vector<uint16_t> events;
static std::map<uint16_t, EventDataHandler> event_handler_map;

static bool isEnableVerboseLog = false;

static void print_someip_info(uint16_t methodID,  uint8_t* data,  size_t length)
{
    ALOGD("Send SOME/IP message methodID: 0x%0x, payload length: %d", methodID, length);
}

static void QtiWifiRpcInitEventHandler()
{
    events.clear();
    event_handler_map.clear();
}

static int registerAidlService()
{
    std::string instance = std::string() + QtiWifiRpc::descriptor + "/default";

    if (AServiceManager_addService(
                iQtiWifi->asBinder().get(),
                instance.c_str()) != STATUS_OK)
                return 1;
    return 0;
}

static void QtiWifiRpcAvailabilityHandler(int32_t service_id, int32_t instance_id, bool available)
{
    ALOGI("QtiWifi Rpc service [%04x:%04x] %s.", service_id, instance_id, available ? "available" : "unavailable");

    if (available) {
        if (registerAidlService()) {
            ALOGE("Register qtiwifi rpc aidl service failed.");
        } else {
            ALOGI("Register qtiwifi rpc aidl service success.");
        }
    } else {
        LOG(FATAL) << "SOMEIP connection lost";
    }
}

static void QtiWifiRpcEventHandler(std::shared_ptr<SomeipMessage> event)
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

static void QtiWifiRpcMessageHandler(std::shared_ptr<SomeipMessage> message)
{
    if (!message)
        return;

    if (message->isEvent())
        QtiWifiRpcEventHandler(message);
}

static std::shared_ptr<SomeipMessage> QtiWifiRpcSendRequestAndWaitReply(
    uint16_t method_id, const std::vector<uint8_t>& payload)
{
    if (!client)
        return nullptr;

    auto request = std::make_shared<SomeipMessage>(
                SomeipMessage::createRequest(WIFI_QTIWIFI_SERVICE_ID, QTIWIFI_INSTANCE_ID,
                                            method_id, payload, true));

    return client->sendRequestAndWaitForReply(request);
}

ndk::ScopedAStatus WifiParam2NdkStatus(HalStatusParam& param)
{
    if (param.status == 0)
        return ndk::ScopedAStatus::ok();

    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(param.status,
                                                                   param.info.c_str());
}

void qtiWifiRpc()
{
    iQtiWifi =  ndk::SharedRefBase::make<QtiWifiRpc>();

    QtiWifiRpcInitEventHandler();
    SomeipCallback callback(&QtiWifiRpcAvailabilityHandler,
                           &QtiWifiRpcMessageHandler);
    SomeipContext context(WIFI_QTIWIFI_SERVICE_ID, QTIWIFI_INSTANCE_ID,
                      QTIWIFI_EVENTGROUP_ID, events);
    Someip::setup(callback);
    client = std::make_shared<SomeipClient>(QTIWIFI_CLIENT_APP_NAME, context);
    if (!client || !client->start(true)) {
        ALOGE("QtiWifi Someip client start failed.");
        Someip::destroy();
    }
}

void qtiWifiRpcDeinit()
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

ndk::ScopedAStatus SomeipMsgTransportWithReplyStatus(uint16_t type, vector<uint8_t>& payload)
{
    if (isEnableVerboseLog)
        print_someip_info(type, payload.data(), payload.size());

    auto resp = QtiWifiRpcSendRequestAndWaitReply(type, payload);
    if (!resp)
        return QtiWifiCreateStatus(QtiWifiStatusCode::FAILURE,
            "no someip response message received");

    HalStatusParam param;
    if (!WifiParseHalStatus(resp->getData(), resp->getLength(), param))
        return QtiWifiCreateStatus(QtiWifiStatusCode::FAILURE,
            "invalid someip response status");

    return WifiParam2NdkStatus(param);
}

std::shared_ptr<SomeipMessage> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload)
{
    if (isEnableVerboseLog)
        print_someip_info(type, payload.data(), payload.size());

    auto resp = QtiWifiRpcSendRequestAndWaitReply(type, payload);
    if (!resp)
        ALOGE("no someip response message %04x received", type);

    return resp;
}
