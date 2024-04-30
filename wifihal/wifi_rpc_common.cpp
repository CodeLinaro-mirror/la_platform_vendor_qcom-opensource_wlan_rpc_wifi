/*
 * Copyright (c) 2023-2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */
#include <android-base/logging.h>
#include <utils/Log.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <thread>

#include "wifi_rpc_common.h"
#include "someip_api.h"
#include "wifi_api.h"

#define MAX_SOMEIP_START_TIMEOUT_IN_SEC     60

#define WAIT_REPLY_TIMEOUT_MICROSECOND      500
#define WAIT_REPLY_TIMEOUT_MS_FOR_TP_MSG    2000

#define SOMEIP_TP_MSG_TYPE(type) \
    ((type) == WIFI_STA_IFACE_GET_DEBUG_RX_PACKET_FATES_REQ || \
     (type) == WIFI_STA_IFACE_GET_DEBUG_TX_PACKET_FATES_REQ || \
     (type) == WIFI_STA_IFACE_GET_LINK_LAYER_STATS_REQ)

static std::mutex mutex;

static std::condition_variable condition;

static vector<uint8_t>  replyMsg;

static HalStatusParam  replyStatus;

static std::shared_ptr<std::thread> someip_client_thread_t;

static WifiRpc* iwifi_rpc;

static bool isEnableVerboseLog = false;

enum class RpcState {STOPPED, STARTED, AVAILABLE};

RpcState state_ = RpcState::STOPPED;

#define REGISTER_WIFI_EVENT_COUNT 6

static uint16_t s_wifi_event_id[REGISTER_WIFI_EVENT_COUNT] =
{
    WIFI_ON_SUBSYSTEM_RESTART_IND,
    WIFI_CHIP_ON_RADIO_MODE_CHANGE_IND,
    WIFI_STA_IFACE_ON_BACKGROUND_FULL_SCAN_RESULT_IND,
    WIFI_STA_IFACE_ON_BACKGROUND_SCAN_FAILURE_IND,
    WIFI_STA_IFACE_ON_BACKGROUND_SCAN_RESULTS_IND,
    WIFI_STA_IFACE_ON_RSSI_THRESHOLD_BREACHED_IND,
};

static vector<uint8_t>  array2vector(uint8_t* data, size_t length)
{
   vector<uint8_t> result;
   for (int i = 0 ; i < length; i++)
       result.push_back(data[i]);
   return result;
}

static void  print_someip_info(uint16_t methodID,  uint8_t* data,  size_t length)
{
    ALOGD("%s: SOME/IP message methodID: 0x%0x, payload length: %d", __func__, methodID, length);
}

static void handleParseHalStatus(uint8_t *data, size_t length)
{
    HalStatusParam param;
    if (WifiParseHalStatus(data, length, param)) {
        replyStatus.status = param.status;
        replyStatus.info = param.info;
        condition.notify_one();
    } else {
        ALOGE("%s: message parse failure", __func__);
    }

}

static void handleExtractMessage(uint8_t *data, size_t length)
{
    vector<uint8_t> tmp = array2vector(data, length);
    replyMsg.assign(tmp.begin(), tmp.end());
    condition.notify_one();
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

static void wifiSomeipDataCallback(uint16_t message_type, uint8_t *data, size_t length)
{
    if (isEnableVerboseLog) {
        ALOGD("recevie SOME/IP message");
        print_someip_info(message_type, data, length);
    }

    switch (message_type) {
        case WIFI_START_REQ:
        case WIFI_STOP_REQ:
        {
             handleParseHalStatus(data, length);
             break;
        }
        case WIFI_IS_STARTED_REQ:
        {
             handleExtractMessage(data, length);
             break;
        }
        case WIFI_ON_SUBSYSTEM_RESTART_IND:
        {
             handleWifiEventSubsystemRestart(data, length);
             break;
        }
        case WIFI_CHIP_CONFIGURE_CHIP_REQ:
        case WIFI_CHIP_CREATE_AP_IFACE_REQ:
        case WIFI_CHIP_REMOVE_AP_IFACE_REQ:
        case WIFI_CHIP_REMOVE_STA_IFACE_REQ:
        case WIFI_CHIP_SELECT_TX_POWER_SCENARIO_REQ:
        case WIFI_CHIP_RESET_TX_POWER_SCENARIO_REQ:
        case WIFI_CHIP_SET_LATENCY_MODE_REQ:
        case WIFI_CHIP_SET_MULTI_STA_PRIMARY_CONNECTION_REQ:
        case WIFI_CHIP_SET_MULTI_STA_USE_CASE_REQ:
        case WIFI_CHIP_SET_COEX_UNSAFE_CHANNELS_REQ:
        case WIFI_CHIP_SET_COUNTRY_CODE_REQ:
        case WIFI_CHIP_ENABLE_STA_CHANNEL_FOR_PEER_NETWORK_REQ:
        case WIFI_CHIP_TRIGGER_SUBSYSTEM_RESTART_REQ:
        case WIFI_CHIP_SET_MLO_MODE_REQ:
        case WIFI_CHIP_START_LOGGING_TO_DEBUG_RING_BUFFER_REQ:
        case WIFI_CHIP_FORCE_DUMP_TO_DEBUG_RING_BUFFER_REQ:
        case WIFI_CHIP_FLUSH_RING_BUFFER_TO_FILE_REQ:
        case WIFI_CHIP_STOP_LOGGING_TO_DEBUG_RING_BUFFER_REQ:
        case WIFI_CHIP_ENABLE_DEBUG_ERROR_ALERTS_REQ:
        {
             handleParseHalStatus(data, length);
             break;
        }
        case WIFI_CHIP_CREATE_STA_IFACE_REQ:
        case WIFI_CHIP_GET_FEATURE_SET_REQ:
        case WIFI_CHIP_REQUEST_CHIP_DEBUG_INFO_REQ:
        case WIFI_CHIP_GET_USABLE_CHANNELS_REQ:
        case WIFI_CHIP_GET_SUPPORTED_RADIO_COMBINATIONS_REQ:
        case WIFI_CHIP_GET_WIFI_CHIP_CAPABILITIES_REQ:
        case WIFI_CHIP_GET_DEBUG_RING_BUFFERS_STATUS_REQ:
        case WIFI_CHIP_GET_DEBUG_HOST_WAKE_REASON_STATS_REQ:
        {
             handleExtractMessage(data, length);
             break;
        }
        case WIFI_CHIP_ON_RADIO_MODE_CHANGE_IND:
        {
             handleWifiChipEventRaidoModeChange(data, length);
             break;
        }
        case WIFI_STA_IFACE_GET_NAME_REQ:
        case WIFI_STA_IFACE_GET_FEATURE_SET_REQ:
        case WIFI_STA_IFACE_GET_APF_PACKET_FILTER_CAPABILITIES_REQ:
        case WIFI_STA_IFACE_READ_APF_PACKET_FILTER_DATA_REQ:
        case WIFI_STA_IFACE_GET_BACKGROUND_SCAN_CAPABILITIES_REQ:
        case WIFI_STA_IFACE_GET_LINK_LAYER_STATS_REQ:
        case WIFI_STA_IFACE_GET_ROAMING_CAPABILITIES_REQ:
        case WIFI_STA_IFACE_GET_FACTORY_MAC_ADDRESS_REQ:
        case WIFI_STA_IFACE_GET_DEBUG_TX_PACKET_FATES_REQ:
        case WIFI_STA_IFACE_GET_DEBUG_RX_PACKET_FATES_REQ:
        {
             handleExtractMessage(data, length);
             break;
        }
        case WIFI_STA_IFACE_INSTALL_APF_PACKET_FILTER_REQ:
        case WIFI_STA_IFACE_START_BACKGROUND_SCAN_REQ:
        case WIFI_STA_IFACE_STOP_BACKGROUND_SCAN_REQ:
        case WIFI_STA_IFACE_ENABLE_LINK_LAYER_STATS_COLLECTION_REQ:
        case WIFI_STA_IFACE_DISABLE_LINK_LAYER_STATS_COLLECTION_REQ:
        case WIFI_STA_IFACE_START_RSSI_MONITORING_REQ:
        case WIFI_STA_IFACE_STOP_RSSI_MONITORING_REQ:
        case WIFI_STA_IFACE_CONFIGURE_ROAMING_REQ:
        case WIFI_STA_IFACE_ENABLE_ND_OFFLOAD_REQ:
        case WIFI_STA_IFACE_START_SENDING_KEEP_ALIVE_PACKETS_REQ:
        case WIFI_STA_IFACE_STOP_SENDING_KEEP_ALIVE_PACKETS_REQ:
        case WIFI_STA_IFACE_START_DEBUG_PACKET_FATE_MONITORING_REQ:
        case WIFI_STA_IFACE_SET_MAC_ADDRESS_REQ:
        case WIFI_STA_IFACE_SET_SCAN_MODE_REQ:
        case WIFI_STA_IFACE_SET_DTIM_MULTIPLIER_REQ:
        {
             handleParseHalStatus(data, length);
             break;
        }
        case WIFI_STA_IFACE_ON_BACKGROUND_FULL_SCAN_RESULT_IND:
        {
             handleWifiStaIfaceEventOnBackgroundFullScanResult(data, length);
             break;
        }
        case WIFI_STA_IFACE_ON_BACKGROUND_SCAN_FAILURE_IND:
        {
             handleWifiStaIfaceEventOnBackgroundScanFailure(data, length);
             break;
        }
        case WIFI_STA_IFACE_ON_BACKGROUND_SCAN_RESULTS_IND:
        {
             handleWifiStaIfaceEventOnBackgroundScanResults(data, length);
             break;
        }
        case WIFI_STA_IFACE_ON_RSSI_THRESHOLD_BREACHED_IND:
        {
             handleWifiStaIfaceEventOnRssiThresholdBreached(data, length);
             break;
        }
    }

}

static void wifiConnectionAvailableCallback(bool available)
{
    if (available) {
        ALOGI("wifiHal connection is available.");
        if (state_ == RpcState::STARTED) {
            state_ = RpcState::AVAILABLE;
        }
    } else {
        ALOGI("wifiHal connection is unavailable.");
        if (state_ == RpcState::AVAILABLE) {
            state_ = RpcState::STOPPED;
            LOG(FATAL) << "wifiHal connection: available --> unavailable";
        }
    }
}

static void initRegisterInfo(SomeipRegisterInfo& registerInfo)
{
    memset(&registerInfo, 0, sizeof(SomeipRegisterInfo));

    registerInfo.context.app_name = WIFI_CLIENT_APP_NAME;
    registerInfo.context.service_id = WIFI_HAL_SERVICE_ID;
    registerInfo.context.service_instance_id = WIFI_INSTANCE_ID;
    registerInfo.context.eventgroup_id = WIFI_EVENTGROUP_ID;
    registerInfo.context.event_id = s_wifi_event_id;
    registerInfo.context.event_id_number = REGISTER_WIFI_EVENT_COUNT;

    registerInfo.dataCallback = wifiSomeipDataCallback;
    registerInfo.availableCallback = wifiConnectionAvailableCallback;
}

static bool wifiOpenSomeip()
{
    SomeipRegisterInfo registerInfo;

    initRegisterInfo(registerInfo);

    someip_init(&registerInfo);

    return someip_open();

}

static void wifiSomeIPThreadCreate()
{
    uint32_t timeout_in_sec = 1;
    uint32_t total_timeout = 0;
    do
    {
        if (wifiOpenSomeip())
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

ndk::ScopedAStatus WifiParam2NdkStatus(HalStatusParam& param)
{
    if (param.status == 0)
        return ndk::ScopedAStatus::ok();

    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(param.status,
                                                                   param.info.c_str());
}

void wifiRpc(WifiRpc* iwifi)
{
    iwifi_rpc = iwifi;
    if (state_ == RpcState::STOPPED) {
        someip_client_thread_t = std::make_shared<std::thread>(&wifiSomeIPThreadCreate);
        state_ = RpcState::STARTED;
    }

}

void wifiRpcDeinit()
{
    iwifi_rpc = nullptr;
    someip_close();

    if(someip_client_thread_t) {
        if (someip_client_thread_t->joinable())
            someip_client_thread_t->join();
    }

    someip_deinit();
    state_ = RpcState::STOPPED;

}


bool isWifiSomeIPConnectionAvailable()
{
    return (state_ == RpcState::AVAILABLE);
}

ndk::ScopedAStatus SomeipMsgTransportWithReplyStatus(uint16_t type, vector<uint8_t>& payload)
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
            replyStatus.status = 9 ;//ERROR_UNKOWN
            replyStatus.info = "wait someip response message timeout" ;
            return WifiParam2NdkStatus(replyStatus);
        }

        return WifiParam2NdkStatus(replyStatus);
    } else {
        ALOGE("send SOME/IP message 0x%x fail", type);
        replyStatus.status = 9 ;//ERROR_UNKOWN
        replyStatus.info = "send someip message fail";
        return WifiParam2NdkStatus(replyStatus);
    }

}

std::pair<vector<uint8_t>, ndk::ScopedAStatus> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload)
{
    if (isEnableVerboseLog) {
        ALOGD("Send SOME/IP message");
        print_someip_info(type, payload.data(), payload.size());
    }

    if (someip_send_request(type, payload.data(), payload.size())) {

        //set the time to wait for reply from service side
        uint32_t timeout = WAIT_REPLY_TIMEOUT_MICROSECOND;
        if (SOMEIP_TP_MSG_TYPE(type))
            timeout = WAIT_REPLY_TIMEOUT_MS_FOR_TP_MSG;

        std::chrono::steady_clock::time_point elapsed(
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout));

        std::unique_lock<std::mutex> reply_lock(mutex);

        if (condition.wait_until(reply_lock, elapsed) == std::cv_status::timeout) {
            ALOGE("timeout occurs while waiting for SOME/IP response message 0x%0x", type);
            replyStatus.status = 9; //ERROR_UNKOWN
            replyStatus.info = "wait someip response message timeout";
            return {vector<uint8_t>(), WifiParam2NdkStatus(replyStatus)};
        }

        return {replyMsg, ndk::ScopedAStatus::ok()};
    } else{
        ALOGE("send SOME/IP message 0x%x fail", type);
        replyStatus.status = 9 ;//ERROR_UNKOWN
        replyStatus.info = "send someip message fail";
        return {vector<uint8_t>(), WifiParam2NdkStatus(replyStatus)};
    }

}
