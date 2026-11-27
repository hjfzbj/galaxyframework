// src/codec/announce.cpp
// 0x1020/0x1022 编解码实现。底层用 protozero；换库时只改本文件。

#include "codec/announce.hpp"

#include <new>  // std::bad_alloc

#include "protozero/pbf_reader.hpp"
#include "protozero/pbf_writer.hpp"

namespace sgs_plugin {
namespace codec {

namespace {

// 公告文本比昵称长得多，故单独放宽上限（方案书 6.2 第 8 条：
// 单条 content ≤ 4096 字符 ≈ 12KB，50 条 ≈ 600KB 压缩前）。
constexpr std::size_t kMaxAnnouncePayloadBytes = 700 * 1024;

bool check_payload(const uint8_t* data, std::size_t len) {
    return data != nullptr && len > 0 && len <= kMaxAnnouncePayloadBytes;
}

// 统一的编解码骨架：把 protozero 的异常转成 bool（C ABI 红线）。
template <typename Fn>
bool guard(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return false;
    }
}

// 嵌套 Announcement 编码：1=id 2=title 3=content 4=publish_at
void write_item(protozero::pbf_writer& w, uint32_t tag,
                const AnnouncementItem& it) {
    protozero::pbf_writer sub(w, tag);
    if (it.id != 0) sub.add_int32(1, it.id);
    if (!it.title.empty()) sub.add_string(2, it.title);
    if (!it.content.empty()) sub.add_string(3, it.content);
    if (it.publish_at != 0) sub.add_int64(4, it.publish_at);
}

}  // namespace

bool decode_announcement_list_req(const uint8_t* data, std::size_t len,
                                  AnnouncementListReq* out) {
    if (!check_payload(data, len) || out == nullptr) return false;
    return guard([&]() {
        out->req_id = 0;
        protozero::pbf_reader r(reinterpret_cast<const char*>(data), len);
        while (r.next()) {
            switch (r.tag()) {
                case 1:
                    out->req_id = r.get_uint32();
                    break;
                default:
                    r.skip();  // 未知字段：向前兼容
                    break;
            }
        }
        return true;
    });
}

bool encode_announcement_list_rsp(const AnnouncementListRsp& in,
                                  std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    return guard([&]() {
        out->clear();
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.req_id != 0) w.add_uint32(1, in.req_id);
            if (in.code != 0) w.add_int32(2, in.code);
            if (in.revision != 0) w.add_uint32(3, in.revision);
            for (const auto& it : in.items) {
                write_item(w, 4, it);
            }
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

bool encode_announcement_changed_push(const AnnouncementChangedPush& in,
                                      std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    return guard([&]() {
        out->clear();
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.revision != 0) w.add_uint32(1, in.revision);
            if (in.enabled_count != 0) w.add_int32(2, in.enabled_count);
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

bool encode_banner_push(const BannerPush& in, std::vector<uint8_t>* out) {
    if (out == nullptr) return false;
    return guard([&]() {
        out->clear();
        std::string buf;
        {
            protozero::pbf_writer w(buf);
            if (in.banner_id != 0) w.add_uint32(1, in.banner_id);
            if (!in.text.empty()) w.add_string(2, in.text);
            if (in.duration_ms > 0) w.add_int32(3, in.duration_ms);
            if (in.repeat > 0) w.add_int32(4, in.repeat);
            if (in.speed_px_s > 0) w.add_int32(5, in.speed_px_s);
        }
        out->assign(buf.begin(), buf.end());
        return true;
    });
}

}  // namespace codec
}  // namespace sgs_plugin
