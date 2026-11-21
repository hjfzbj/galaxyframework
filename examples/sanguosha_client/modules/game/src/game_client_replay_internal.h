// modules/game/src/game_client_replay_internal.h —— 回放会话的内部定义
//
// ★为什么单独放头文件：GameClient 以 std::unique_ptr<ReplaySession> 持有它，
//   而 unique_ptr 的析构/构造异常清理需要**完整类型**。只在一个 .cpp 里定义
//   会让另一个 .cpp（game_client.cpp 的构造函数）报 incomplete type。
//   本文件仅服务于 modules/game 内部实现，不对外暴露。
#pragma once

#include "replay/sgsr_format.h"

#include <vector>

struct GameClient::ReplaySession {
    sgs::replay::SgsrReader reader;
    sgs::replay::Header     header;
    sgs::replay::Footer     footer;
    std::vector<sgs::replay::RecordFrame> frames;
    std::vector<int>        turnFrames;   // TurnChangeEvt 所在的帧下标（0 基）
};
