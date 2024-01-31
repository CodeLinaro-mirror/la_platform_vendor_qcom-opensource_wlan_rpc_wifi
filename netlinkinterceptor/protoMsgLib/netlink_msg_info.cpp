/*
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "netlink_msg_info.h"
#include "common_util.h"
#include "nlmsgInfo.pb.h"

using NlmsgInfoProto = netlink::msgInfo::NlmsgInfo;

template<typename ProtoMessageType>
static bool ProtoMessageSerialize(const ProtoMessageType& msg, vector<uint8_t>& payload)
{
    size_t length = msg.ByteSizeLong();
    payload.resize(length);

    return (msg.SerializeToArray(payload.data(), length));
}

bool SerializeNlmsgInfo(const NlmsgInfo& msg, vector<uint8_t>& payload)
{
    NlmsgInfoProto nlmsgProto;
    nlmsgProto.set_nlfamily(msg.nlFamily);
    nlmsgProto.set_pid(msg.pid);
    string* str = nlmsgProto.mutable_nlmsg();
    Vector2String(msg.nlmsg, *str);
    return ProtoMessageSerialize(nlmsgProto, payload);
}

bool DeserializeNlmsgInfo(uint8_t* data, size_t length, NlmsgInfo& msg)
{
    NlmsgInfoProto nlmsgProto;
    bool ret = nlmsgProto.ParseFromArray(data, length);
    if (ret) {
        msg.nlFamily = nlmsgProto.nlfamily();
        msg.pid = nlmsgProto.pid();
        String2Vector(nlmsgProto.nlmsg(), msg.nlmsg);
    }

    return ret;
}
