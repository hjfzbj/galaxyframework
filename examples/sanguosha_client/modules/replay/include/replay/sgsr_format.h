// replay/sgsr_format.h —— 录像文件格式 *.sgsr（fmt_version=2），方案书 12.5
//
// ★本文件为**纯 C++17、零 Qt 依赖**：录像格式是纯字节序列化，与 UI/网络无关。
//   目的：① 可在无 Qt 环境编译验证与对拍；② 录制/回放的核心（fp 对拍）必须可单测。
//
// 文件布局：
//   [Header]  固定 + 变长（client_version/sgs_core_version/... 为 varstring）
//   [Records] 逐帧变长，循环直到 Footer
//   [Footer]  total_frames + game_over_result + crc32 + end_magic
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sgs {
namespace replay {

constexpr uint16_t kFmtVersion = 2;
// hero_id 槽位固定宽度（可容纳 "zhugeliang@jxts" 形式 + null 终止符）
constexpr std::size_t kHeroIdSlotLen = 24;

struct RecordFrame {
    uint64_t             seq        = 0;   // 与协议 seq/ask_seq 一致，uint64 不截断
    uint16_t             msg_id     = 0;
    std::vector<uint8_t> payload;          // ★已解压的 protobuf 原始负载
    uint64_t             state_fp   = 0;   // 应用本帧后 GameState::fingerprint64()
    uint32_t             recv_ts_ms = 0;   // 相对对局开始 ms（回放节奏控制）
};

struct SeatResult {
    uint8_t seat        = 0;
    uint8_t role        = 0;
    int32_t score_delta = 0;
    bool    fled        = false;
};

struct Header {
    std::string client_version;
    std::string sgs_core_version;
    std::string protocol_version;
    std::string mode_id;
    uint8_t     seat_count         = 0;
    int32_t     play_time_sec      = 0;
    uint32_t    ask_time_ms_preset = 0;
    uint32_t    ask_time_ms_default = 0;
    uint8_t     lord_seat          = 0;
    int64_t     record_start_ts_ms = 0;

    struct Player {
        uint8_t     seat      = 0;
        int64_t     player_id = 0;
        std::string nickname;
        bool        is_ai     = false;
    };
    std::vector<Player> players;
    // 每座位固定 24B 槽位，开局全填 '\0'；武将确定时 seek 回写
    std::vector<std::string> hero_ids;
};

struct Footer {
    uint32_t             total_frames = 0;
    uint8_t              winner_side  = 0;
    std::vector<SeatResult> results;
    uint32_t             crc32        = 0;
};

// —— CRC32（zlib 的 crc32 封装；与框架/录像校验口径一致）——
uint32_t crc32_of(const uint8_t* data, std::size_t len);

// —— 写入 ——
// Writer 保证 Footer 的 total_frames 与 crc32 在 close() 时回填（录制开始时帧数未知）。
class SgsrWriter {
public:
    SgsrWriter();
    // 打开并写 Header；hero_ids 槽位预分配 seat_count 个空槽
    bool open(const std::string& path, const Header& h, std::string* err);
    // 追加一帧（payload 必须是**解压后**字节）
    bool append_frame(const RecordFrame& f, std::string* err);
    // 回填 hero_id 到 Header 固定槽位（seek 覆盖，★不用 varstring）
    bool patch_hero_id(uint8_t seat, const std::string& hero_id, std::string* err);
    // 写 Footer（total_frames + result + crc32 + end_magic）并关闭
    bool close(const Footer& f, std::string* err);
    bool is_open() const { return fd_ >= 0; }

private:
    int      fd_ = -1;
    uint32_t frames_ = 0;
    std::size_t hero_slot_off_ = 0;   // hero_ids 区在文件中的偏移
    uint8_t  seat_count_ = 0;
    // crc 累计：覆盖 Header + Records + total_frames + game_over_result
    uint32_t crc_ = 0;
    void     crc_add(const uint8_t* d, std::size_t n);
};

// —— 读取 ——
class SgsrReader {
public:
    bool open(const std::string& path, std::string* err);
    const Header& header() const { return header_; }
    // 逐帧读取；返回 false 且 *eof=true 表示正常结束
    bool next_frame(RecordFrame* f, bool* eof, std::string* err);
    // 读 Footer 并校验 crc32（★任一字节损坏都会被 crc 拦下）
    bool read_footer(Footer* f, std::string* err);
    // ★CRC 校验：重算 [0, crc 字段之前) 的全部字节并与 Footer.crc32 比对。
    //   任一字节损坏（传输/落盘）都会被拦下。
    bool verify_crc(std::string* err);
    void close();

    // ★Footer 定长计算（供"帧区何时结束"的判定）：
    //   total_frames(4) + winner_side(1) + result_count(1)
    //   + result_count * 7(seat1+role1+delta4+fled1) + crc32(4) + "END."(4)
    //   ★result_count 恒等于 seat_count：GameOverPush.results 每个座位一条。
    static std::size_t footer_size(uint8_t seat_count);

private:
    int         fd_ = -1;
    Header      header_;
    uint32_t    crc_ = 0;
    std::size_t records_end_ = 0;   // 帧区结束偏移（= filesize - footer_size）
    std::size_t header_end_  = 0;   // Header 结束偏移（= 帧区起点）
};

}  // namespace replay
}  // namespace sgs
