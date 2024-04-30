/*
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */
#include <android-base/logging.h>
#include <utils/Log.h>
#include <thread>
#include "nlinterceptor_someip_manage.h"
#include "someip_api.h"

#define MAX_WAIT_CONNECT_AVAILABLE_SEC 30

#define MAX_SOMEIP_START_TIMEOUT_IN_SEC  60

#define WAIT_REPLY_TIMEOUT_MICROSECOND 500

static std::mutex mutex;

static std::condition_variable condition;

static vector<uint8_t>  replyMsg;

static std::shared_ptr<std::thread> someip_client_thread_t;

static bool isNlinterceptorRpcInitialized = false;

static bool isEnableVerboseLog = false;

enum class RpcState {STOPPED, STARTED, AVAILABLE};

RpcState state_ = RpcState::STOPPED;

//map remote netlink socket pid to its nlmsg recevie queue
static map<LibInterceptedSocket, queue<vector<uint8_t>>*> maps;

static vector<uint8_t>  array2vector(uint8_t* data, size_t length)
{
   vector<uint8_t> result;
   for (int i = 0 ; i < length; i++)
       result.push_back(data[i]);
   return result;
}

static void handleExtractSyncReplyMessage(uint8_t *data, size_t length)
{
    vector<uint8_t> tmp = array2vector(data, length);
    replyMsg.assign(tmp.begin(), tmp.end());
    condition.notify_one();
}

static void handleExtractAsyncMessage(uint8_t *data, size_t length)
{
    NlmsgInfo  msgInfo;
    if (DeserializeNlmsgInfo(data, length, msgInfo)) {
        LibInterceptedSocket socket(msgInfo.nlFamily, msgInfo.pid);
        auto socketIt = maps.find(socket);
        if (socketIt != maps.end()) {
            auto& nlmsgQueue = socketIt->second;
            nlmsgQueue->push(msgInfo.nlmsg);
        } else { 
            ALOGE("%s: not found msg queue for nlSocket(nlfamily： %d, pid: %d)", 
                  __func__, msgInfo.nlFamily, msgInfo.pid);
        }
    }
		
}

static void  print_someip_info(uint16_t methodID,  uint8_t* data,  size_t length)
{
    ALOGD("%s: SOME/IP message methodID: 0x%0x, payload length: %d", __func__, methodID, length);
}

static uint16_t s_interceptor_event_id[INTERCEPTOR_EVENT_COUNT] = 
                               { INTERCEPTOR_ON_RECEIVE_RESPONSE_IND, INTERCEPTOR_ON_RECEIVE_SUBCRIBLE_IND };

static void interceptorSomeipDataCallback(uint16_t message_type, uint8_t *data, size_t length)
{
    if (isEnableVerboseLog) {
        ALOGD("recevie SOME/IP message");
        print_someip_info(message_type, data, length);
    }

    switch (message_type) {
        case INTERCEPTOR_SEND_NLMSG_REQ:
        {
            //remote side will send event with ID 'INTERCEPTOR_ON_RECEIVE_RESPONSE_IND' as response
	    //instead of sending response message with ID 'INTERCEPTOR_SEND_NLMSG_REQ'
            break;
        }
        case INTERCEPTOR_ON_RECEIVE_RESPONSE_IND:
        case INTERCEPTOR_ON_RECEIVE_SUBCRIBLE_IND:
        {
            //extract the nlmsg from data, save it on nlmsg queue
            handleExtractAsyncMessage(data, length);
            break;
        }
        case INTERCEPTOR_CREATE_SOCKET_REQ:
        case INTERCEPTOR_CLOSE_SOCKET_REQ:
        case INTERCEPTOR_SUBSCRIBE_GROUP_REQ:
        case INTERCEPTOR_UNSUBSCRIBE_GROUP_REQ:
        {
             handleExtractSyncReplyMessage(data, length);
             break;
        }
	default:
        {
            ALOGE("the method/event ID 0x%0x is invalid", message_type);
	    break;
        }
    }
}

static void interceptorConnectionAvailableCallback(bool available)
{

   if (available) {
       ALOGI("interceptor connection is available.");
       if (state_ == RpcState::STARTED) {
           state_ = RpcState::AVAILABLE;
       }
    } else {
       ALOGI("interceptor connection is unavailable.");
       if (state_ == RpcState::AVAILABLE) {
           state_ = RpcState::STOPPED;
           LOG(FATAL) << "interceptor connection: available --> unavailable";
       }
    }

}

static void initRegisterInfo(SomeipRegisterInfo& registerInfo)
{
    memset(&registerInfo, 0, sizeof(SomeipRegisterInfo));

    registerInfo.context.app_name = INTERCEPTOR_CLIENT_APP_NAME;
    registerInfo.context.service_id = WIFI_COND_SERVICE_ID;
    registerInfo.context.service_instance_id = INTERCEPTOR_INSTANCE_ID;
    registerInfo.context.eventgroup_id = INTERCEPTOR_EVENTGROUP_ID;
    registerInfo.context.event_id = s_interceptor_event_id;
    registerInfo.context.event_id_number = INTERCEPTOR_EVENT_COUNT;

    registerInfo.dataCallback = interceptorSomeipDataCallback;
    registerInfo.availableCallback = interceptorConnectionAvailableCallback;
}

static bool interceptorOpenSomeIp()
{
    SomeipRegisterInfo registerInfo;

    initRegisterInfo(registerInfo);

    someip_init(&registerInfo);

    return someip_open();
}

static void interceptorSomeIpThreadCreate()
{
    uint32_t timeout_in_sec = 1;
    uint32_t total_timeout = 0;
    do
    {
        if (interceptorOpenSomeIp())
        {
            /* Succeed to open someip */
            break;
        }
        else
        {
            ALOGE("%s: fail to open someip", __func__);
            /* Start someip every 1 second, until timeout occurs */
            if (total_timeout < MAX_SOMEIP_START_TIMEOUT_IN_SEC)
            {
                sleep(timeout_in_sec);
                total_timeout += timeout_in_sec;
            }
            else
            {
                /* Fail to start someip in timeout */
                ALOGE("%s: fail to start someip in %d sec", __func__, total_timeout);
                break;
            }
        }

    }
    while (1);
}

void nlinterceptorRpcInit()
{
    if (state_ == RpcState::STOPPED) {
        someip_client_thread_t = std::make_shared<std::thread>(&interceptorSomeIpThreadCreate);
        state_ = RpcState::STARTED;
    }
}

void nlinterceptorRpcDeinit()
{
    someip_close();

    if(someip_client_thread_t) {
        if (someip_client_thread_t->joinable())
            someip_client_thread_t->join();
    }

    someip_deinit();

    state_ = RpcState::STOPPED;

    maps.clear();
	
}

bool isConnectionAvailableOverPolling()
{
    uint32_t total_wait_sec = 0;
    uint32_t wait_interval_sec = 1;
    while (total_wait_sec < (MAX_WAIT_CONNECT_AVAILABLE_SEC + 1)) {
        if (state_ == RpcState::AVAILABLE) {
            ALOGD("Interceptor connection is available after sec %u", total_wait_sec);
            return true;
        }

	sleep(wait_interval_sec);

	total_wait_sec += wait_interval_sec;

    }

    ALOGE("Interceptor waiting connection is timeout after sec %u", MAX_WAIT_CONNECT_AVAILABLE_SEC);
    return false;
}

void registerRemoteSocket(int32_t nlFamily, int32_t pid, queue<vector<uint8_t>>* nlmsgFromRemoteQueue)
{
    maps.emplace(LibInterceptedSocket(nlFamily, pid), nlmsgFromRemoteQueue);
}

bool SomeipMsgTransportWithoutReply(uint16_t type, vector<uint8_t>& payload)
{

    if (isEnableVerboseLog) {
        ALOGD("Send SOME/IP message");
        print_someip_info(type, payload.data(), payload.size());
    }

    return (someip_send_request(type, payload.data(), payload.size()));

}

std::pair<vector<uint8_t>, bool> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload)
{

    if (isEnableVerboseLog) {
        ALOGD("Send SOME/IP message");
        print_someip_info(type, payload.data(), payload.size());
    }

    if (someip_send_request(type, payload.data(), payload.size())) {

        //set the time to wait for reply from service side
        std::chrono::steady_clock::time_point elapsed(
            std::chrono::steady_clock::now()
            + std::chrono::milliseconds(WAIT_REPLY_TIMEOUT_MICROSECOND));

        std::unique_lock<std::mutex> reply_lock(mutex);

        if (condition.wait_until(reply_lock, elapsed) == std::cv_status::timeout) {
               ALOGE("timeout occurs while waiting for SOME/IP response message 0x%0x", type);
               return {vector<uint8_t>(), false};
        }

        return {replyMsg, true};
    } else {
            ALOGE("send SOME/IP message 0x%x fail", type);
            return {vector<uint8_t>(), false};
    }
}
