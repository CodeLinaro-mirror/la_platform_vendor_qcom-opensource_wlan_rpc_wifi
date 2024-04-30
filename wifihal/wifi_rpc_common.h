/*
 * Copyright (c) 2023-2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <unistd.h>
#include <string>
#include <map>
#include <utility>

#include <aidl/android/hardware/wifi/IWifi.h>
#include "wifi_rpc.h"
#include "wifi_msg.h"
#include "wifi_chip_msg.h"
#include "wifi_sta_iface_msg.h"
#include "wifi_ap_iface_msg.h"
#include "wifi_msg_common.h"
#include "wifi_service_someip_def.h"
#include "common_util.h"

using std::string;
using std::vector;
using aidl::android::hardware::wifi::WifiRpc;

ndk::ScopedAStatus WifiParam2NdkStatus(HalStatusParam& param);

void wifiRpc(WifiRpc* iwifi);

void wifiRpcDeinit();

ndk::ScopedAStatus SomeipMsgTransportWithReplyStatus(uint16_t type, vector<uint8_t>& payload);

std::pair<vector<uint8_t>, ndk::ScopedAStatus> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload);
