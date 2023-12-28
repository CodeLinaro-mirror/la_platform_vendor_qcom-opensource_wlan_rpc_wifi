// Copyright (c) 2023 Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause-Clear


#pragma once

#include <aidl/android/hardware/wifi/BnWifi.h>

#include "wifi_chip_rpc.h"
#include "wifi_feature_flags.h"
#include "wifi_legacy_hal.h"
#include "wifi_legacy_hal_factory.h"
#include "wifi_mode_controller.h"

using aidl::android::hardware::wifi::BnWifi;
using aidl::android::hardware::wifi::legacy_hal::WifiLegacyHalFactory;
using aidl::android::hardware::wifi::mode_controller::WifiModeController;
using aidl::android::hardware::wifi::feature_flags::WifiFeatureFlags;

/**
 * Create wifi AIDL instance for RPC
 *
 *   interfaces: wifi interface
 *
 *   return: wifi AIDL instance for RPC
 */
std::shared_ptr<BnWifi> createWifiRpc(
		const std::shared_ptr<::android::wifi_system::InterfaceTool> iface_tool,
		const std::shared_ptr<WifiLegacyHalFactory> legacy_hal_factory,
		const std::shared_ptr<WifiModeController> mode_controller,
		const std::shared_ptr<WifiFeatureFlags> feature_flags);
