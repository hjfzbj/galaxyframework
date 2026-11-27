// src/codec/announce.hpp
//
// 0x1020 / 0x1022 公告区消息的编解码封装（方案书 6.2）。
//
// 【与 account.hpp 同一设计】
//   protobuf wire 读写全部收在 .cpp，对外只暴露稳定 C++ 结构体。
//   换序列化库只改 .cpp，业务层与字段号不受影响。
//
// 【字段号契约】sgs_core/src/proto/sgs_announce.proto（只作契约，不参与构建）。
//
// 【0x1022 是单向推送】
//   客户端不回执，故只有 encode、没有 decode，也不需要注册 Req handler。
//   它必须由插件**自构完整 wire 帧**后 broadcastGlobal（框架该 API 只裸写
//   字节，不建帧、不压缩；方案书 2.5 推送红线）。
//
// 【0x1020 的 Rsp 不要自行建帧】
//   走 handler 返回值，由框架自动建帧并对 ≥256B 的 payload 做 gzip。

#ifndef SGS_PLUGIN_CODEC_ANNOUNCE_HPP
#define SGS_PLUGIN_CODEC_ANNOUNCE_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgs_plugin {
namespace codec {

// 单条公告在 wire 上的形态（方案书 6.2 的嵌套 Announcement）。
struct AnnouncementItem {
    int32_t id = 0;
    std::string title;
    std::string content;
    int64_t publish_at = 0;  // ms epoch；解析失败置 0
};

// ---- 0x1020 拉取公告 ----
struct AnnouncementListReq {
    uint32_t req_id = 0;
};
struct AnnouncementListRsp {
    uint32_t req_id = 0;
    int32_t code = 0;  // 0=成功；10030 请求非法
    uint32_t revision = 0;
    std::vector<AnnouncementItem> items;  // 仅 enabled=true，按 publish_at 倒序
};

// ---- 0x1022 公告变化推送（单向）----
struct AnnouncementChangedPush {
    uint32_t revision = 0;
    int32_t enabled_count = 0;
};

// ---- 0x1023 服务端定时横幅推送（单向）----
// ★与 0x1020 公告列表是两套机制：公告列表由客户端拉取（类新闻），横幅只在
//   cron 命中时由服务端主动广播一次；不重放、不随客户端启动出现。
struct BannerPush {
    uint32_t banner_id = 0;      // 自增；客户端只以"收到即新通知"为准
    std::string text;            // 横幅正文（UTF-8）
    int32_t duration_ms = 60000; // 展示总时长上限（到点必消失）
    int32_t repeat = 3;          // 滚动轮数
    int32_t speed_px_s = 90;     // 滚动速度（像素/秒）
};

bool decode_announcement_list_req(const uint8_t* data, std::size_t len,
                                  AnnouncementListReq* out);
bool encode_announcement_list_rsp(const AnnouncementListRsp& in,
                                  std::vector<uint8_t>* out);
bool encode_announcement_changed_push(const AnnouncementChangedPush& in,
                                      std::vector<uint8_t>* out);
bool encode_banner_push(const BannerPush& in, std::vector<uint8_t>* out);

}  // namespace codec
}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_CODEC_ANNOUNCE_HPP
