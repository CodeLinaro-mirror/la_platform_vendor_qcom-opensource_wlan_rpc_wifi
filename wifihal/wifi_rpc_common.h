/*
 * Copyright (c) 2023 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <unistd.h>
#include <string>
#include <map>

#include <aidl/android/hardware/wifi/IWifi.h>
#include "wifi_rpc.h"
#include "wifi_reqcfm.h"
#include "wifi_chip_reqcfm.h"
#include "wifi_sta_iface_reqcfm.h"
#include "wifi_ap_iface_reqcfm.h"
#include "wifi_service_someip_def.h"
#include "common_util.h"

using std::string;
using std::vector;
using aidl::android::hardware::wifi::WifiRpc;

typedef struct {
int32_t status;
string  info;
} StatusParam;

template <typename T>
ndk::ScopedAStatus WifiParam2NdkStatus(T &param)
{
	if (param.status == 0)
		return ndk::ScopedAStatus::ok();

    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(param.status,
                                                                   param.info.c_str());
}

void wifiRpc(WifiRpc* iwifi);

void wifiRpcDeinit();

ndk::ScopedAStatus SomeipMsgTransportWithReplyStatus(uint16_t type, vector<uint8_t>& payload);

vector<uint8_t> SomeipMsgTransportWithReplyMsg(uint16_t type, vector<uint8_t>& payload);
