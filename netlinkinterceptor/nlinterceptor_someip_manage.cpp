/*
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */
#include <android-base/logging.h>
#include <utils/Log.h>
#include <thread>
#include <cutils/properties.h>
#include <someip_client.h>

#include "nlinterceptor_someip_manage.h"

using qti::hal::rpc::Someip;
using qti::hal::rpc::SomeipCallback;
using qti::hal::rpc::SomeipClient;
using qti::hal::rpc::SomeipContext;
using qti::hal::rpc::SomeipMessage;

#define MAX_WAIT_CONNECT_AVAILABLE_SEC 30

static std::shared_ptr<SomeipClient> client;

//map remote netlink socket pid to its nlmsg recevie queue
static map<LibInterceptedSocket, std::shared_ptr<SomeipPayloadQueue>> maps;

static std::vector<uint16_t> interceptor_event_ids = {
    INTERCEPTOR_ON_RECEIVE_RESPONSE_IND,
    INTERCEPTOR_ON_RECEIVE_SUBCRIBLE_IND
};

static void handleExtractAsyncMessage(uint8_t *data, size_t length)
{
    NlmsgInfo  msgInfo;
    if (DeserializeNlmsgInfo(data, length, msgInfo)) {
        LibInterceptedSocket socket(msgInfo.nlFamily, msgInfo.pid);
        auto socketIt = maps.find(socket);
        if (socketIt != maps.end()) {
            auto& nlmsgQueue = socketIt->second;
            nlmsgQueue->push(std::make_shared<std::vector<uint8_t>>(msgInfo.nlmsg));
        } else {
            ALOGE("%s: not found msg queue for nlSocket(nlfamily： %u, pid: %u)",
                  __func__, uint32_t(msgInfo.nlFamily), uint32_t(msgInfo.pid));
        }
    }
}

static void interceptorSomeipMessageCallback(std::shared_ptr<SomeipMessage> message)
{
    if (message && message->isEvent()) {
        ALOGD("Recv event methodID: 0x%0x, payload length: %d",
              message->getMethodId(), message->getLength());
        handleExtractAsyncMessage(message->getData(), message->getLength());
    }
}

static void interceptorConnectionAvailableCallback(uint16_t service_id, uint16_t instance_id, bool available)
{

    ALOGI("interceptor rpc service [%04x:%04x] %s", service_id, instance_id,
          available ? "available" : "unavailable");

    if (available) {
       ALOGI("SOMEIP connection available.");
       property_set("ctl.start", "wificond");
    } else {
       ALOGI("SOMEIP connection unavailable.");
       property_set("ctl.stop", "wificond");
       LOG(FATAL) << "stop wificond, SOMEIP connection lost";
    }
}

void nlinterceptorRpcInit()
{
    if (client) {
        ALOGI("nlinterceptor rpc client already created");
        return;
    }

    SomeipCallback callback(&interceptorConnectionAvailableCallback,
                            &interceptorSomeipMessageCallback);
    SomeipContext context(WIFI_COND_SERVICE_ID, INTERCEPTOR_INSTANCE_ID,
                          INTERCEPTOR_EVENTGROUP_ID, interceptor_event_ids);

    Someip::setup(callback);
    client = std::make_shared<SomeipClient>(INTERCEPTOR_CLIENT_APP_NAME, context);
    if (!client || !client->start(true)) {
        ALOGE("nlinterceptor rpc client start fail");
        client = nullptr;
        Someip::destroy();
    }
}

void nlinterceptorRpcDeinit()
{
    if (client) {
        client->stop();
        client->deinit();
        client.reset();
        Someip::destroy();
    }

    maps.clear();
}

bool isConnectionAvailableOverPolling()
{
    uint32_t total_wait_sec = 0;
    uint32_t wait_interval_sec = 1;
    while (total_wait_sec < (MAX_WAIT_CONNECT_AVAILABLE_SEC + 1)) {
        if (client && client->isServiceAvailable()) {
            ALOGD("SOMEIP connection available after sec %u", total_wait_sec);
            return true;
        }

        sleep(wait_interval_sec);

        total_wait_sec += wait_interval_sec;
    }

    ALOGE("SOMEIP connection timeout after sec %u", MAX_WAIT_CONNECT_AVAILABLE_SEC);
    return false;
}

void registerRemoteSocket(int32_t nlFamily, int32_t pid, std::shared_ptr<SomeipPayloadQueue> nlmsgFromRemoteQueue)
{
    //if key of maps is the same, overwrite the value stored in map.
    //remote side will not create socket after already creating two sockets.
    //that means local side will always maintain two remote pid and two queues.
    //once wificond restarts, need to overwrite the nlmsgFromRemoteQueue stored in maps
    //since LibInterceptedSocket(nlFamily, pid) is the same.
    maps[LibInterceptedSocket(nlFamily, pid)] = nlmsgFromRemoteQueue;
}

bool SomeipMsgTransportWithoutReply(uint16_t type, vector<uint8_t>& payload)
{
    if (!client)
        return false;

    ALOGD("Send request method: 0x%4x length: %d", type, payload.size());

    auto request = std::make_shared<SomeipMessage>(
        SomeipMessage::createRequest(WIFI_COND_SERVICE_ID,
            INTERCEPTOR_INSTANCE_ID, type, payload, true));
    return client->sendMessage(request);
}

std::shared_ptr<SomeipMessage> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload)
{
    if (!client)
        return nullptr;

    ALOGD("Send request method: 0x%4x length: %d", type, payload.size());

    auto request = std::make_shared<SomeipMessage>(
        SomeipMessage::createRequest(WIFI_COND_SERVICE_ID,
            INTERCEPTOR_INSTANCE_ID, type, payload, true));
    auto reply = client->sendRequestAndWaitForReply(request);

    if (reply)
        ALOGD("Recv response method: 0x%04x length: %d", reply->getMethodId(), reply->getLength());
    else
        ALOGE("No response for request method: 0x%4x", type);

    return reply;
}
