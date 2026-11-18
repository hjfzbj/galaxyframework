// replay/sgsr_format.cpp —— sgsr v2 实现（纯 C++17，零 Qt）
#include "replay/sgsr_format.h"

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sgs {
namespace replay {

namespace {

const char kMagic[]     = "SGSR";
const char kEndMagic[]  = "END.";

// ★O_BINARY（Windows/MinGW 必需）
//   缺省为**文本模式**：写入时 0x0A 会被展开成 0x0D 0x0A，读取时再折叠回来。
//   后果：① close() 回读重算 CRC 用的是"折叠后"的字节，与文件实际字节不一致；
//         ② verify_crc() 用 file_size-8 作上界，而 file_size 是**物理**字节数、
//            读出来却是**逻辑**字节数 → 覆盖区间整体错位 → CRC 必失败。
//   Linux 无此转换，故沙箱（Linux）永远测不出，只在 Windows 上必现。
#ifdef O_BINARY
constexpr int kOBinary = O_BINARY;
#else
constexpr int kOBinary = 0;
#endif

void put_be16(std::vector<uint8_t>& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    o.push_back(static_cast<uint8_t>(v & 0xFF));
}
void put_be32(std::vector<uint8_t>& o, uint32_t v) {
    for (int i = 3; i >= 0; --i) o.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}
void put_be64(std::vector<uint8_t>& o, uint64_t v) {
    for (int i = 7; i >= 0; --i) o.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}
void put_varstring(std::vector<uint8_t>& o, const std::string& s) {
    const uint16_t n = static_cast<uint16_t>(s.size());
    put_be16(o, n);
    o.insert(o.end(), s.begin(), s.end());
}
void put_i32(std::vector<uint8_t>& o, int32_t v) { put_be32(o, static_cast<uint32_t>(v)); }
void put_i64(std::vector<uint8_t>& o, int64_t v) { put_be64(o, static_cast<uint64_t>(v)); }

// 读取侧的小缓冲读取器
class FileReader {
public:
    explicit FileReader(int fd) : fd_(fd) {}
    bool read_exact(void* dst, std::size_t n) {
        auto* p = static_cast<uint8_t*>(dst);
        std::size_t got = 0;
        while (got < n) {
            ssize_t r = ::read(fd_, p + got, n - got);
            if (r < 0) { if (errno == EINTR) continue; return false; }
            if (r == 0) return false;
            got += static_cast<std::size_t>(r);
        }
        return true;
    }
    bool read_u8(uint8_t* v)   { return read_exact(v, 1); }
    bool read_u16(uint16_t* v) { uint8_t b[2]; if (!read_exact(b, 2)) return false;
                                 *v = static_cast<uint16_t>((b[0] << 8) | b[1]); return true; }
    bool read_u32(uint32_t* v) { uint8_t b[4]; if (!read_exact(b, 4)) return false;
                                 *v = (static_cast<uint32_t>(b[0]) << 24) |
                                      (static_cast<uint32_t>(b[1]) << 16) |
                                      (static_cast<uint32_t>(b[2]) << 8) | b[3]; return true; }
    bool read_u64(uint64_t* v) { uint8_t b[8]; if (!read_exact(b, 8)) return false;
                                 uint64_t x = 0; for (int i = 0; i < 8; ++i) x = (x << 8) | b[i];
                                 *v = x; return true; }
    bool read_varstring(std::string* s) {
        uint16_t n = 0;
        if (!read_u16(&n)) return false;
        s->resize(n);
        if (n > 0 && !read_exact(&(*s)[0], n)) return false;
        return true;
    }
    // 供 CRC 累计：记录本次 read 的字节（由调用方在 read 后手工累计更简单，此处不自动累计）
    int fd() const { return fd_; }
private:
    int fd_;
};

}  // namespace

std::size_t SgsrReader::footer_size(uint8_t seat_count) {
    // total_frames(4) + winner_side(1) + result_count(1) + N*7 + crc32(4) + "END."(4)
    return 4u + 1u + 1u + static_cast<std::size_t>(seat_count) * 7u + 4u + 4u;
}

uint32_t crc32_of(const uint8_t* data, std::size_t len) {
    return static_cast<uint32_t>(::crc32(0u, reinterpret_cast<const Bytef*>(data),
                                         static_cast<uInt>(len)));
}

// ---------------- Writer ----------------

void SgsrWriter::crc_add(const uint8_t* d, std::size_t n) {
    crc_ = static_cast<uint32_t>(
        ::crc32(crc_, reinterpret_cast<const Bytef*>(d), static_cast<uInt>(n)));
}

SgsrWriter::SgsrWriter() = default;

bool SgsrWriter::open(const std::string& path, const Header& h, std::string* err) {
    if (fd_ >= 0) { if (err) *err = "already open"; return false; }
    // ★O_RDWR 而非 O_WRONLY：close() 需回读已写字节重算 CRC（hero 槽位会被事后回写）
    // ★O_BINARY：见文件顶部说明，缺则 Windows 下 CRC 必失败
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | kOBinary, 0644);
    if (fd_ < 0) { if (err) *err = "open failed: " + path; return false; }

    std::vector<uint8_t> o;
    o.insert(o.end(), kMagic, kMagic + 4);
    put_be16(o, kFmtVersion);
    put_varstring(o, h.client_version);
    put_varstring(o, h.sgs_core_version);
    put_varstring(o, h.protocol_version);
    put_varstring(o, h.mode_id);
    o.push_back(h.seat_count);
    put_i32(o, h.play_time_sec);
    put_be32(o, h.ask_time_ms_preset);
    put_be32(o, h.ask_time_ms_default);
    o.push_back(h.lord_seat);
    put_i64(o, h.record_start_ts_ms);
    o.push_back(static_cast<uint8_t>(h.players.size()));
    for (const auto& p : h.players) {
        o.push_back(p.seat);
        put_i64(o, p.player_id);
        put_varstring(o, p.nickname);
        o.push_back(p.is_ai ? 1 : 0);
    }
    // ★hero_ids：每座位固定 kHeroIdSlotLen 字节槽位，全部填 '\0'
    hero_slot_off_ = o.size();
    seat_count_    = h.seat_count;
    const std::size_t slots = static_cast<std::size_t>(h.seat_count) * kHeroIdSlotLen;
    o.insert(o.end(), slots, 0);

    crc_ = 0;
    crc_add(o.data(), o.size());
    // 一次性写出
    std::size_t off = 0;
    while (off < o.size()) {
        ssize_t w = ::write(fd_, o.data() + off, o.size() - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (err) *err = "write header failed";
            ::close(fd_);
            fd_ = -1;
            return false;
        }
        off += static_cast<std::size_t>(w);
    }
    frames_ = 0;
    return true;
}

bool SgsrWriter::patch_hero_id(uint8_t seat, const std::string& hero_id, std::string* err) {
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    if (seat >= seat_count_) { if (err) *err = "seat out of range"; return false; }
    // ★定长槽位原地覆盖（变长 varstring 无法安全 seek 覆盖，故禁止）
    uint8_t buf[kHeroIdSlotLen];
    std::memset(buf, 0, sizeof(buf));
    const std::size_t n = (hero_id.size() < kHeroIdSlotLen - 1) ? hero_id.size()
                                                                : kHeroIdSlotLen - 1;
    if (n > 0) std::memcpy(buf, hero_id.data(), n);
    const off_t target = static_cast<off_t>(hero_slot_off_) +
                         static_cast<off_t>(seat) * static_cast<off_t>(kHeroIdSlotLen);
    if (::lseek(fd_, target, SEEK_SET) < 0) { if (err) *err = "lseek failed"; return false; }
    std::size_t off = 0;
    while (off < sizeof(buf)) {
        ssize_t w = ::write(fd_, buf + off, sizeof(buf) - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (err) *err = "patch hero write failed";
            return false;
        }
        off += static_cast<std::size_t>(w);
    }
    // 回到文件尾，保证后续 append_frame 追加正确
    if (::lseek(fd_, 0, SEEK_END) < 0) { if (err) *err = "lseek end failed"; return false; }
    return true;
}

bool SgsrWriter::append_frame(const RecordFrame& f, std::string* err) {
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    std::vector<uint8_t> o;
    put_be64(o, f.seq);
    put_be16(o, f.msg_id);
    put_be32(o, static_cast<uint32_t>(f.payload.size()));
    o.insert(o.end(), f.payload.begin(), f.payload.end());
    put_be64(o, f.state_fp);
    put_be32(o, f.recv_ts_ms);

    crc_add(o.data(), o.size());
    std::size_t off = 0;
    while (off < o.size()) {
        ssize_t w = ::write(fd_, o.data() + off, o.size() - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (err) *err = "write frame failed";
            return false;
        }
        off += static_cast<std::size_t>(w);
    }
    ++frames_;
    return true;
}

bool SgsrWriter::close(const Footer& f, std::string* err) {
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    // Footer 结构：total_frames(u32) + winner_side(u8) + results + crc32(u32) + "END."
    std::vector<uint8_t> body;
    put_be32(body, frames_);                    // ★回填真实帧数（Header 不占位）
    body.push_back(f.winner_side);
    body.push_back(static_cast<uint8_t>(f.results.size()));
    for (const auto& r : f.results) {
        body.push_back(r.seat);
        body.push_back(r.role);
        put_i32(body, r.score_delta);
        body.push_back(r.fled ? 1 : 0);
    }
    // ★CRC 覆盖 Header + Records + total_frames + game_over_result（不含 crc 自身与 end_magic）
    //   ★★必须**回读文件重算**，不能用增量 crc_：
    //   patch_hero_id() 会在 Header 写完之后**回写** hero 槽位，
    //   增量 crc_ 记录的是"改写前"的 Header，与最终文件字节不一致
    //   （实测：不重算则 verify_crc 必失败）。故此处从文件头读到当前位置重算。
    {
        const off_t cur = ::lseek(fd_, 0, SEEK_CUR);
        if (cur < 0) { if (err) *err = "lseek cur failed"; ::close(fd_); fd_ = -1; return false; }
        const std::size_t upto = static_cast<std::size_t>(cur);
        std::vector<uint8_t> prev(upto);
        ::lseek(fd_, 0, SEEK_SET);
        std::size_t got = 0;
        while (got < upto) {
            ssize_t r = ::read(fd_, prev.data() + got, upto - got);
            if (r < 0) {
                if (errno == EINTR) continue;
                if (err) *err = "read back for crc failed";
                ::close(fd_);
                fd_ = -1;
                return false;
            }
            if (r == 0) break;
            got += static_cast<std::size_t>(r);
        }
        crc_ = crc32_of(prev.data(), got);
        crc_add(body.data(), body.size());
        // 回到文件尾准备写 Footer
        ::lseek(fd_, 0, SEEK_END);
    }
    std::vector<uint8_t> tail = body;
    put_be32(tail, crc_);
    tail.insert(tail.end(), kEndMagic, kEndMagic + 4);

    std::size_t off = 0;
    while (off < tail.size()) {
        ssize_t w = ::write(fd_, tail.data() + off, tail.size() - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            if (err) *err = "write footer failed";
            ::close(fd_);
            fd_ = -1;
            return false;
        }
        off += static_cast<std::size_t>(w);
    }
    ::close(fd_);
    fd_ = -1;
    return true;
}

// ---------------- Reader ----------------

bool SgsrReader::open(const std::string& path, std::string* err) {
    // ★O_BINARY：必须与 Writer 一致，否则读取时 \r\n 折叠会导致 CRC 覆盖区间错位
    fd_ = ::open(path.c_str(), O_RDONLY | kOBinary);
    if (fd_ < 0) { if (err) *err = "open failed: " + path; return false; }
    FileReader r(fd_);
    uint8_t magic[4];
    if (!r.read_exact(magic, 4)) { if (err) *err = "read magic failed"; return false; }
    if (std::memcmp(magic, kMagic, 4) != 0) { if (err) *err = "bad magic"; return false; }
    uint16_t fmt = 0;
    if (!r.read_u16(&fmt)) { if (err) *err = "read fmt failed"; return false; }
    if (fmt != kFmtVersion) { if (err) *err = "fmt_version mismatch"; return false; }
    if (!r.read_varstring(&header_.client_version))  { if (err) *err = "hdr:client_version"; return false; }
    if (!r.read_varstring(&header_.sgs_core_version)){ if (err) *err = "hdr:core_version"; return false; }
    if (!r.read_varstring(&header_.protocol_version)){ if (err) *err = "hdr:proto_version"; return false; }
    if (!r.read_varstring(&header_.mode_id))         { if (err) *err = "hdr:mode_id"; return false; }
    uint8_t u8 = 0;
    if (!r.read_u8(&u8)) { if (err) *err = "hdr:seat_count"; return false; }
    header_.seat_count = u8;
    uint32_t u32 = 0;
    if (!r.read_u32(&u32)) { if (err) *err = "hdr:play_time"; return false; }
    header_.play_time_sec = static_cast<int32_t>(u32);
    if (!r.read_u32(&header_.ask_time_ms_preset))  { if (err) *err = "hdr:ask_preset"; return false; }
    if (!r.read_u32(&header_.ask_time_ms_default)) { if (err) *err = "hdr:ask_default"; return false; }
    if (!r.read_u8(&header_.lord_seat))            { if (err) *err = "hdr:lord_seat"; return false; }
    {
        uint64_t u64 = 0;
        if (!r.read_u64(&u64)) { if (err) *err = "hdr:start_ts"; return false; }
        header_.record_start_ts_ms = static_cast<int64_t>(u64);
    }
    uint8_t pc = 0;
    if (!r.read_u8(&pc)) { if (err) *err = "hdr:players_count"; return false; }
    header_.players.resize(pc);
    for (uint8_t i = 0; i < pc; ++i) {
        auto& p = header_.players[i];
        if (!r.read_u8(&p.seat))      { if (err) *err = "hdr:player.seat"; return false; }
        {
            uint64_t pid = 0;
            if (!r.read_u64(&pid))    { if (err) *err = "hdr:player.pid"; return false; }
            p.player_id = static_cast<int64_t>(pid);
        }
        if (!r.read_varstring(&p.nickname)) { if (err) *err = "hdr:player.nick"; return false; }
        if (!r.read_u8(&u8))          { if (err) *err = "hdr:player.is_ai"; return false; }
        p.is_ai = (u8 != 0);
    }
    header_.hero_ids.clear();
    header_.hero_ids.reserve(header_.seat_count);
    for (uint8_t i = 0; i < header_.seat_count; ++i) {
        char slot[kHeroIdSlotLen];
        if (!r.read_exact(slot, kHeroIdSlotLen)) { if (err) *err = "hdr:hero_slot"; return false; }
        // 定长槽位按 null 截断取字符串
        std::size_t n = 0;
        while (n < kHeroIdSlotLen && slot[n] != '\0') ++n;
        header_.hero_ids.emplace_back(slot, n);
    }
    header_end_ = static_cast<std::size_t>(::lseek(fd_, 0, SEEK_CUR));
    crc_ = 0;
    // ★帧区结束偏移 = 文件尾 − Footer 定长（Footer.result_count 恒 = seat_count）
    const off_t fend = ::lseek(fd_, 0, SEEK_END);
    if (fend < 0) { if (err) *err = "lseek end failed"; return false; }
    const std::size_t fsz = footer_size(header_.seat_count);
    if (static_cast<std::size_t>(fend) < fsz) { if (err) *err = "file too small"; return false; }
    records_end_ = static_cast<std::size_t>(fend) - fsz;
    if (records_end_ < header_end_) { if (err) *err = "bad records region"; return false; }
    // 定位回帧区起点供 next_frame 使用
    if (::lseek(fd_, static_cast<off_t>(header_end_), SEEK_SET) < 0) {
        if (err) *err = "lseek to records failed";
        return false;
    }
    return true;
}

bool SgsrReader::next_frame(RecordFrame* f, bool* eof, std::string* err) {
    if (eof) *eof = false;
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    // ★边界判定：当前偏移 + 最小帧长(8+8+2+4+0) 超出帧区结束 → 帧已读完
    const off_t here = ::lseek(fd_, 0, SEEK_CUR);
    if (here < 0) { if (err) *err = "lseek failed"; return false; }
    if (static_cast<std::size_t>(here) >= records_end_) {
        if (eof) *eof = true;
        return false;
    }
    FileReader r(fd_);
    uint64_t seq = 0;
    if (!r.read_u64(&seq)) { if (err) *err = "frame:seq"; return false; }
    uint16_t msg = 0;
    if (!r.read_u16(&msg)) { if (err) *err = "frame:msg_id"; return false; }
    uint32_t plen = 0;
    if (!r.read_u32(&plen)) { if (err) *err = "frame:payload_len"; return false; }
    if (plen > 1048576u) { if (err) *err = "frame:payload_len too big"; return false; }
    if (f) {
        f->seq    = seq;
        f->msg_id = msg;
        f->payload.resize(plen);
        if (plen > 0 && !r.read_exact(f->payload.data(), plen)) {
            if (err) *err = "frame:payload";
            return false;
        }
        uint64_t fp = 0;
        if (!r.read_u64(&fp)) { if (err) *err = "frame:state_fp"; return false; }
        f->state_fp = fp;
        if (!r.read_u32(&f->recv_ts_ms)) { if (err) *err = "frame:recv_ts"; return false; }
    } else {
        // 调用方只要计数：跳过 payload + fp + ts
        ::lseek(fd_, static_cast<off_t>(plen) + 8 + 4, SEEK_CUR);
    }
    return true;
}

bool SgsrReader::read_footer(Footer* f, std::string* err) {
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    // ★自定位到帧区结束处，不依赖调用方把位置留在哪：
    //   原实现"从当前位置读"，一旦上游多/少读若干字节就会整段错位，
    //   且失败时只报 "footer:total_frames"，看不出是**定位**错了还是**格式**错了。
    if (::lseek(fd_, static_cast<off_t>(records_end_), SEEK_SET) < 0) {
        if (err) *err = "footer:seek to records_end failed";
        return false;
    }
    FileReader r(fd_);
    uint32_t total = 0;
    if (!r.read_u32(&total)) { if (err) *err = "footer:total_frames"; return false; }
    uint8_t winner = 0;
    if (!r.read_u8(&winner)) { if (err) *err = "footer:winner"; return false; }
    uint8_t rc = 0;
    if (!r.read_u8(&rc))     { if (err) *err = "footer:result_count"; return false; }
    if (f) {
        f->total_frames = total;
        f->winner_side  = winner;
        f->results.clear();
        f->results.reserve(rc);
        for (uint8_t i = 0; i < rc; ++i) {
            SeatResult sr;
            if (!r.read_u8(&sr.seat)) { if (err) *err = "footer:seat"; return false; }
            if (!r.read_u8(&sr.role)) { if (err) *err = "footer:role"; return false; }
            uint32_t d = 0;
            if (!r.read_u32(&d))      { if (err) *err = "footer:delta"; return false; }
            sr.score_delta = static_cast<int32_t>(d);
            uint8_t fl = 0;
            if (!r.read_u8(&fl))      { if (err) *err = "footer:fled"; return false; }
            sr.fled = (fl != 0);
            f->results.push_back(sr);
        }
        uint32_t crc = 0;
        if (!r.read_u32(&crc))       { if (err) *err = "footer:crc"; return false; }
        f->crc32 = crc;
        // ★footer_size(seat_count) 是按 result_count == seat_count 推断帧区边界的。
        //   若两者不等，说明写入侧打破了该不变量，边界已错、帧区解析不可信——
        //   显式报出，避免"读出一堆垃圾却显示通过"。
        if (rc != header_.seat_count) {
            if (err) *err = "footer:result_count(" + std::to_string(unsigned(rc)) +
                            ") != seat_count(" + std::to_string(unsigned(header_.seat_count)) + ")";
            return false;
        }
        uint8_t em[4];
        if (!r.read_exact(em, 4))    { if (err) *err = "footer:end_magic"; return false; }
        if (std::memcmp(em, kEndMagic, 4) != 0) { if (err) *err = "footer:bad end_magic"; return false; }
    }
    return true;
}

bool SgsrReader::verify_crc(std::string* err) {
    if (fd_ < 0) { if (err) *err = "not open"; return false; }
    // ★保存调用方的读位置并在**所有返回路径**恢复：
    //   本函数会把位置一路推到 EOF（先 SEEK_SET 读正文、再定位到尾部读 crc）。
    //   不恢复的话，紧随其后的 next_frame() 一上来就 SEEK_CUR == EOF，
    //   判定 here >= records_end_ 直接 eof → **0 帧**，随后 read_footer 在 EOF 处
    //   读 u32 失败报 "footer:total_frames"。
    //   （实测：CRC 修好后此缺陷才暴露——此前 CRC 先失败、提前 return 掩盖了它。）
    const off_t saved = ::lseek(fd_, 0, SEEK_CUR);
    if (saved < 0) { if (err) *err = "lseek cur failed"; return false; }

    bool ok = false;
    std::string e;
    {
        // crc 覆盖区间：[0, file_size - 8)  即去掉 crc32(4) + "END."(4)
        const off_t fend = ::lseek(fd_, 0, SEEK_END);
        if (fend < 0) { e = "lseek end failed"; goto done; }
        if (fend < 8) { e = "file too small"; goto done; }
        const std::size_t upto = static_cast<std::size_t>(fend) - 8u;

        std::vector<uint8_t> buf(upto);
        ::lseek(fd_, 0, SEEK_SET);
        std::size_t off = 0;
        while (off < upto) {
            ssize_t r = ::read(fd_, buf.data() + off, upto - off);
            if (r < 0) {
                if (errno == EINTR) continue;
                e = "read for crc failed";
                goto done;
            }
            if (r == 0) break;
            off += static_cast<std::size_t>(r);
        }
        const uint32_t calc = crc32_of(buf.data(), off);

        // 读 Footer 中记录的 crc32
        uint8_t tail[8];
        ::lseek(fd_, static_cast<off_t>(upto), SEEK_SET);
        if (!FileReader(fd_).read_exact(tail, 8)) { e = "read crc failed"; goto done; }
        const uint32_t stored = (static_cast<uint32_t>(tail[0]) << 24) |
                                (static_cast<uint32_t>(tail[1]) << 16) |
                                (static_cast<uint32_t>(tail[2]) << 8) |
                                static_cast<uint32_t>(tail[3]);
        if (calc != stored) {
            e = "crc mismatch: calc=" + std::to_string(calc) +
                " stored=" + std::to_string(stored);
            goto done;
        }
        ok = true;
    }

done:
    ::lseek(fd_, saved, SEEK_SET);   // ★恢复调用方位置
    if (!ok && err) *err = e;
    return ok;
}

void SgsrReader::close() {
    if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
}

}  // namespace replay
}  // namespace sgs
