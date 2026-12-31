// The recorder's software encoder (recorder_backend.h, docs/RECORDER.md): x264 (H.264) and vo-aacenc (AAC) into an .mp4,
// where there's no hardware encoder to be had: the PS5. Portable, so a Mac build with BLITZ_SOFT_RECORDER can test it
// (BLITZ_RECORD_SOFT=1) and tests/recorder_soft_test.sh runs it alone. No mic, no camera.
//
// Made to never lose a clip. The file is written as it's recorded, a fragment (moof + mdat) every 2 seconds, each pushed
// to the disk (fsync): a game that crashes or a console that's switched off leaves a file that plays to its last fragment.
// On a stop the same file becomes a plain .mp4 (a whole index at the end, and the fragments' region turned into one mdat by
// a 16-byte write at its start), which every editor takes; until that write lands it's still the fragmented file. Then it's
// opened again and checked (verify). A write that fails says so at once (failure), not at the end.
//
//   ftyp | free (16 bytes, later the mdat's header) | moov (tracks, no samples) | moof mdat | moof mdat | ... | moov (whole)
//
// Threads: the present thread copies the frame into a queue slot, nothing more. One worker turns BGRA into NV12 (BT.709,
// limited range), encodes and writes; x264 has threads of its own. A frame that finds the queue full is dropped and counted.
//
// Times: the clip's first video frame is time 0 (audio before it is left out). A hole in the audio (the core re-placed it)
// is filled with silence. No B frames: a sample's decode and presentation times are the same.
#include "recorder_backend.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" {
#include <x264.h>
#include <voAAC.h>
#include <cmnMemory.h>
}

namespace blitz::recorder {
    namespace {
        constexpr int vi = 60;                  // the core's video times: 1/60 s
        constexpr uint32_t video_scale = 60000;  // the video track's: 1000 a VI
        constexpr uint32_t movie_scale = 1000;
        constexpr int aac_frame = 1024;
        // vo-aacenc's delay: what it puts out starts this many samples before the sound given to it. The audio track's edit
        // list skips it (tests/recorder_soft_test.sh measures a click's place against a flash's).
        constexpr int aac_delay = 1600;
        constexpr size_t max_audio_queue = 2000;  // buffers

        // ---- Boxes ------------------------------------------------------------------------------------------------------

        struct Bytes {
            std::vector<uint8_t> d;
            void u8(uint32_t v) { d.push_back(uint8_t(v)); }
            void u16(uint32_t v) { u8(v >> 8); u8(v); }
            void u32(uint32_t v) { u16(v >> 16); u16(v); }
            void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32(uint32_t(v)); }
            void tag(const char* t) { d.insert(d.end(), t, t + 4); }
            void zero(size_t n) { d.insert(d.end(), n, 0); }
            void raw(const void* p, size_t n) { d.insert(d.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
            void set32(size_t at, uint32_t v) { for (int i = 0; i < 4; i++) d[at + i] = uint8_t(v >> (24 - 8 * i)); }
            size_t open(const char* t) { size_t at = d.size(); u32(0); tag(t); return at; }
            size_t open(const char* t, uint32_t version, uint32_t flags) { size_t at = open(t); u32(version << 24 | flags); return at; }
            void close(size_t at) { set32(at, uint32_t(d.size() - at)); }
        };

        struct Sample {
            uint32_t size;
            uint32_t duration;  // in the track's scale
            bool key;
        };
        struct Chunk {
            uint64_t offset;
            uint32_t samples;
        };

        struct Track {
            bool video = false;
            uint32_t id = 0, scale = 0;
            // Every sample written, for the whole index at the end. An hour: 108,000 frames and 169,000 AAC frames, ~3 MB.
            std::vector<Sample> samples;
            std::vector<Chunk> chunks;
            uint64_t duration = 0;  // of the samples written
            // The fragment being gathered.
            std::vector<Sample> part;
            std::vector<uint8_t> data;
        };

        class Mp4 {
        public:
            Track video, audio;
            int width = 0, height = 0, rate = 48000;
            std::vector<uint8_t> sps, pps;

            bool open(const std::string& path, std::string& error) {
                file_path = path;
                fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0666);
                if (fd < 0) return fail("couldn't make the file", error);
                video.video = true;
                video.id = 1;
                video.scale = video_scale;
                audio.id = 2;
                audio.scale = uint32_t(rate);
                Bytes b;
                size_t a = b.open("ftyp");
                b.tag("isom");
                b.u32(0x200);
                for (const char* t : {"isom", "iso6", "iso2", "avc1", "mp41"}) b.tag(t);
                b.close(a);
                region = b.d.size();
                a = b.open("free");
                b.zero(8);
                b.close(a);
                moov(b, false);
                at = b.d.size();
                if (!write_at(b.d, 0, error) || !sync(error)) return false;
                written = at;
                writer = std::thread([this] { write_loop(); });
                return true;
            }

            ~Mp4() { close(); }

            // The fragment gathered so far, written and on the disk.
            bool flush(std::string& error) {
                if (video.part.empty() && audio.part.empty()) return true;
                Bytes b;
                const size_t moof = b.open("moof");
                size_t a = b.open("mfhd", 0, 0);
                b.u32(++sequence);
                b.close(a);
                size_t offsets[2] = {};
                Track* tracks[2] = {&video, &audio};
                for (int i = 0; i < 2; i++) {
                    Track& t = *tracks[i];
                    if (t.part.empty()) continue;
                    const size_t traf = b.open("traf");
                    a = b.open("tfhd", 0, 0x020000);  // offsets from this moof
                    b.u32(t.id);
                    b.close(a);
                    a = b.open("tfdt", 1, 0);
                    b.u64(t.duration);
                    b.close(a);
                    a = b.open("trun", 0, 0x000701);  // data offset; each sample's duration, size, flags
                    b.u32(uint32_t(t.part.size()));
                    offsets[i] = b.d.size();
                    b.u32(0);
                    for (const Sample& s : t.part) {
                        b.u32(s.duration);
                        b.u32(s.size);
                        b.u32(s.key ? 0x02000000 : 0x01010000);
                    }
                    b.close(a);
                    b.close(traf);
                }
                b.close(moof);
                const uint64_t start = at;
                uint64_t data = b.d.size() + 8;
                for (int i = 0; i < 2; i++) {
                    Track& t = *tracks[i];
                    if (t.part.empty()) continue;
                    b.set32(offsets[i], uint32_t(data));
                    t.chunks.push_back({start + data, uint32_t(t.part.size())});
                    data += t.data.size();
                    for (const Sample& s : t.part) t.duration += s.duration;
                    t.samples.insert(t.samples.end(), t.part.begin(), t.part.end());
                    t.part.clear();
                }
                b.u32(uint32_t(8 + video.data.size() + audio.data.size()));
                b.tag("mdat");
                b.raw(video.data.data(), video.data.size());
                b.raw(audio.data.data(), audio.data.size());
                video.data.clear();
                audio.data.clear();
                return put(std::move(b.d), error);
            }

            // The fragmented file made a plain one, in place.
            bool finish(std::string& error) {
                if (!flush(error)) return false;
                const uint64_t end = at;
                Bytes b;
                moov(b, true);
                if (!put(std::move(b.d), error) || !drain(error)) return false;
                Bytes h;
                h.u32(1);
                h.tag("mdat");
                h.u64(end - region);
                if (::pwrite(fd, h.d.data(), h.d.size(), (off_t)region) != (ssize_t)h.d.size()) return fail("couldn't finish the file", error);
                return sync(error);
            }

            // The finished file opened again: its three parts there, and the first and last frame where the index says, whole.
            bool verify(std::string& error) {
                const int f = ::open(file_path.c_str(), O_RDONLY);
                if (f < 0) return fail("the finished clip can't be opened", error);
                const uint64_t size = (uint64_t)::lseek(f, 0, SEEK_END);
                std::string kinds;
                uint64_t p = 0;
                while (p + 8 <= size) {
                    uint8_t h[16] = {};
                    if (::pread(f, h, 16, (off_t)p) < 8) break;
                    uint64_t n = be(h, 4);
                    if (n == 1) n = be(h + 8, 8);
                    kinds.append((const char*)h + 4, 4);
                    if (n < 8 || p + n > size) break;
                    p += n;
                }
                bool ok = p == size && kinds == "ftypmdatmoov" && !video.samples.empty();
                if (ok) {
                    uint64_t last = video.chunks.back().offset;
                    const size_t n = video.samples.size();
                    for (size_t i = n - video.chunks.back().samples; i + 1 < n; i++) last += video.samples[i].size;
                    ok = whole(f, video.chunks.front().offset, video.samples.front().size) && whole(f, last, video.samples.back().size);
                }
                ::close(f);
                if (!ok) error = "the finished clip doesn't read back right (" + kinds + ")";
                return ok;
            }

            void close() {
                if (writer.joinable()) {
                    {
                        std::lock_guard lock(wm);
                        ending = true;
                        wake.notify_all();
                    }
                    writer.join();
                }
                if (fd >= 0) ::close(fd);
                fd = -1;
            }
            uint64_t bytes() const { return at; }
            // How the disk did (after close).
            std::string disk_report() const {
                char out[160];
                std::snprintf(out, sizeof out, "%d parts, %d synced; the slowest write %.2f s, sync %.2f s; at most %.0f MB waiting", parts, syncs, write_max, sync_max,
                              double(waiting_max) / 1e6);
                return out;
            }

        private:
            int fd = -1;
            std::string file_path;
            uint64_t at = 0;      // where the next write goes
            uint64_t region = 0;  // the free box, then the mdat
            uint32_t sequence = 0;

            static uint64_t be(const uint8_t* p, int n) {
                uint64_t v = 0;
                for (int i = 0; i < n; i++) v = v << 8 | p[i];
                return v;
            }
            // A frame's NAL units fill it exactly.
            static bool whole(int f, uint64_t offset, uint32_t size) {
                uint32_t p = 0;
                while (p + 4 < size) {
                    uint8_t h[4];
                    if (::pread(f, h, 4, (off_t)(offset + p)) != 4) return false;
                    p += 4 + (uint32_t)be(h, 4);
                }
                return p == size;
            }
            bool fail(const char* what, std::string& error) {
                const int e = errno;
                fprintf(stderr, "[record] %s: %s\n", what, std::strerror(e));
                error = e == ENOSPC || e == EDQUOT ? "storage is full" : std::string(what);
                return false;
            }
            // The disk has a thread of its own: with something else writing (a game downloading on the PS5), one fsync took a
            // second there, and the encoder waiting for it dropped hundreds of frames.
            static constexpr size_t most_queued = 256u << 20;  // 40 s of 4K; past it the encoder does wait
            std::thread writer;
            mutable std::mutex wm;
            std::condition_variable wake;
            std::deque<std::vector<uint8_t>> queue;
            size_t waiting = 0, waiting_max = 0;
            uint64_t written = 0;  // where the writer is; set before it starts
            bool ending = false, failed = false;
            std::string why;
            // The writer's own: for the log.
            std::chrono::steady_clock::time_point next_sync{};
            double write_max = 0, sync_max = 0;
            int parts = 0, syncs = 0;

            bool write_at(const std::vector<uint8_t>& d, uint64_t where, std::string& error) {
                size_t done = 0;
                while (done < d.size()) {
                    const ssize_t n = ::pwrite(fd, d.data() + done, d.size() - done, (off_t)(where + done));
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) return fail("couldn't write the clip", error);
                    done += (size_t)n;
                }
                return true;
            }
            void write_loop() {
                std::unique_lock lock(wm);
                while (true) {
                    wake.wait(lock, [this] { return ending || !queue.empty(); });
                    if (queue.empty()) return;
                    std::vector<uint8_t> d = std::move(queue.front());
                    queue.pop_front();
                    lock.unlock();
                    std::string error;
                    static const int slow_ms = [] { const char* v = getenv("BLITZ_RECORD_SLOW_DISK"); return v != nullptr ? atoi(v) : 0; }();  // tests
                    if (slow_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
                    // Written, it outlives the game (the system has it); synced, it outlives a power cut too. On a drive busy with
                    // a big download one fsync took 6 s on a PS5, so a slow one is asked for that much less often.
                    using Clock = std::chrono::steady_clock;
                    const auto t0 = Clock::now();
                    bool ok = write_at(d, written, error);
                    const auto t1 = Clock::now();
                    write_max = std::max(write_max, std::chrono::duration<double>(t1 - t0).count());
                    if (ok && t1 >= next_sync) {
                        ok = sync(error);
                        const auto took = Clock::now() - t1;
                        sync_max = std::max(sync_max, std::chrono::duration<double>(took).count());
                        next_sync = Clock::now() + took * 10;
                        syncs++;
                    }
                    parts++;
                    lock.lock();
                    written += d.size();
                    waiting -= d.size();
                    if (!ok) {
                        failed = true;
                        why = error;
                        queue.clear();
                        waiting = 0;
                    }
                    wake.notify_all();
                    if (failed) return;
                }
            }
            // Handed to the writer. False once a write has failed.
            bool put(std::vector<uint8_t>&& d, std::string& error) {
                std::unique_lock lock(wm);
                wake.wait(lock, [this] { return failed || waiting < most_queued; });
                if (failed) {
                    error = why;
                    return false;
                }
                at += d.size();
                waiting += d.size();
                waiting_max = std::max(waiting_max, waiting);
                queue.push_back(std::move(d));
                wake.notify_all();
                return true;
            }
            // All of it on the disk.
            bool drain(std::string& error) {
                std::unique_lock lock(wm);
                wake.wait(lock, [this] { return failed || waiting == 0; });
                if (failed) error = why;
                return !failed;
            }
            bool sync(std::string& error) { return ::fsync(fd) == 0 || errno == EINVAL || errno == ENOTSUP || fail("couldn't write the clip", error); }

            static void matrix(Bytes& b) {
                for (uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u}) b.u32(v);
            }

            uint64_t movie_time(const Track& t, uint64_t d) const { return d * movie_scale / t.scale; }

            void moov(Bytes& b, bool full) {
                const uint64_t sound = audio.duration > aac_delay ? audio.duration - aac_delay : 0;
                const uint64_t v = full ? movie_time(video, video.duration) : 0, s = full ? movie_time(audio, sound) : 0;
                const size_t m = b.open("moov");
                size_t a = b.open("mvhd", 0, 0);
                b.zero(8);
                b.u32(movie_scale);
                b.u32(uint32_t(std::max(v, s)));
                b.u32(0x10000);
                b.u16(0x100);
                b.zero(10);
                matrix(b);
                b.zero(24);
                b.u32(3);
                b.close(a);
                trak(b, video, full, v);
                if (!full || !audio.samples.empty()) trak(b, audio, full, s);
                if (!full) {
                    const size_t x = b.open("mvex");
                    for (uint32_t id : {1u, 2u}) {
                        a = b.open("trex", 0, 0);
                        b.u32(id);
                        b.u32(1);
                        b.zero(12);
                        b.close(a);
                    }
                    b.close(x);
                }
                b.close(m);
            }

            void trak(Bytes& b, const Track& t, bool full, uint64_t movie_duration) {
                const size_t k = b.open("trak");
                size_t a = b.open("tkhd", 0, 3);
                b.zero(8);
                b.u32(t.id);
                b.zero(4);
                b.u32(uint32_t(movie_duration));
                b.zero(8);
                b.u16(0);
                b.u16(t.video ? 0 : 1);
                b.u16(t.video ? 0 : 0x100);
                b.u16(0);
                matrix(b);
                b.u32(t.video ? uint32_t(width) << 16 : 0);
                b.u32(t.video ? uint32_t(height) << 16 : 0);
                b.close(a);
                if (!t.video) {  // past the encoder's delay
                    const size_t e = b.open("edts");
                    a = b.open("elst", 0, 0);
                    b.u32(1);
                    b.u32(uint32_t(movie_duration));
                    b.u32(aac_delay);
                    b.u32(0x10000);
                    b.close(a);
                    b.close(e);
                }
                const size_t md = b.open("mdia");
                a = b.open("mdhd", 1, 0);
                b.zero(16);
                b.u32(t.scale);
                b.u64(full ? t.duration : 0);
                b.u16(0x55C4);  // no language
                b.u16(0);
                b.close(a);
                a = b.open("hdlr", 0, 0);
                b.u32(0);
                b.tag(t.video ? "vide" : "soun");
                b.zero(12);
                const char* name = t.video ? "Video" : "Game sound";
                b.raw(name, std::strlen(name) + 1);
                b.close(a);
                const size_t mi = b.open("minf");
                if (t.video) {
                    a = b.open("vmhd", 0, 1);
                    b.zero(8);
                }
                else {
                    a = b.open("smhd", 0, 0);
                    b.zero(4);
                }
                b.close(a);
                const size_t di = b.open("dinf");
                const size_t dr = b.open("dref", 0, 0);
                b.u32(1);
                a = b.open("url ", 0, 1);
                b.close(a);
                b.close(dr);
                b.close(di);
                const size_t st = b.open("stbl");
                const size_t sd = b.open("stsd", 0, 0);
                b.u32(1);
                if (t.video) avc1(b);
                else mp4a(b);
                b.close(sd);
                tables(b, t, full);
                b.close(st);
                b.close(mi);
                b.close(md);
                b.close(k);
            }

            void avc1(Bytes& b) {
                const size_t e = b.open("avc1");
                b.zero(6);
                b.u16(1);
                b.zero(16);
                b.u16(uint32_t(width));
                b.u16(uint32_t(height));
                b.u32(0x480000);
                b.u32(0x480000);
                b.zero(4);
                b.u16(1);
                b.zero(32);
                b.u16(24);
                b.u16(0xFFFF);
                size_t a = b.open("avcC");
                b.u8(1);
                b.raw(sps.data() + 1, 3);
                b.u8(0xFF);
                b.u8(0xE1);
                b.u16(uint32_t(sps.size()));
                b.raw(sps.data(), sps.size());
                b.u8(1);
                b.u16(uint32_t(pps.size()));
                b.raw(pps.data(), pps.size());
                if (sps[1] == 100) {  // High: 4:2:0, 8 bits
                    for (uint32_t v : {0xFDu, 0xF8u, 0xF8u, 0u}) b.u8(v);
                }
                b.close(a);
                a = b.open("colr");
                b.tag("nclx");
                for (int i = 0; i < 3; i++) b.u16(1);  // BT.709, limited range
                b.u8(0);
                b.close(a);
                b.close(e);
            }

            void mp4a(Bytes& b) {
                const size_t e = b.open("mp4a");
                b.zero(6);
                b.u16(1);
                b.zero(8);
                b.u16(2);
                b.u16(16);
                b.zero(4);
                b.u32(uint32_t(rate) << 16);
                const size_t a = b.open("esds", 0, 0);
                const uint32_t index = rate == 44100 ? 4 : 3;           // 48000
                const uint32_t asc = 2u << 11 | index << 7 | 2u << 3;  // AAC LC, stereo
                b.u8(3); b.u8(25); b.u16(0); b.u8(0);
                b.u8(4); b.u8(17); b.u8(0x40); b.u8(0x15); b.u8(0); b.u16(0); b.u32(192000); b.u32(192000);
                b.u8(5); b.u8(2); b.u16(asc);
                b.u8(6); b.u8(1); b.u8(2);
                b.close(a);
                b.close(e);
            }

            void tables(Bytes& b, const Track& t, bool full) {
                static const std::vector<Sample> no_samples;
                static const std::vector<Chunk> no_chunks;
                const auto& s = full ? t.samples : no_samples;
                const auto& c = full ? t.chunks : no_chunks;
                size_t a = b.open("stts", 0, 0);
                size_t count_at = b.d.size();
                uint32_t count = 0;
                b.u32(0);
                for (size_t i = 0; i < s.size();) {
                    size_t j = i;
                    while (j < s.size() && s[j].duration == s[i].duration) j++;
                    b.u32(uint32_t(j - i));
                    b.u32(s[i].duration);
                    count++;
                    i = j;
                }
                b.set32(count_at, count);
                b.close(a);
                if (t.video && full) {
                    a = b.open("stss", 0, 0);
                    count_at = b.d.size();
                    count = 0;
                    b.u32(0);
                    for (size_t i = 0; i < s.size(); i++) {
                        if (!s[i].key) continue;
                        b.u32(uint32_t(i + 1));
                        count++;
                    }
                    b.set32(count_at, count);
                    b.close(a);
                }
                a = b.open("stsc", 0, 0);
                count_at = b.d.size();
                count = 0;
                b.u32(0);
                for (size_t i = 0; i < c.size(); i++) {
                    if (i > 0 && c[i].samples == c[i - 1].samples) continue;
                    b.u32(uint32_t(i + 1));
                    b.u32(c[i].samples);
                    b.u32(1);
                    count++;
                }
                b.set32(count_at, count);
                b.close(a);
                a = b.open("stsz", 0, 0);
                b.u32(0);
                b.u32(uint32_t(s.size()));
                for (const Sample& x : s) b.u32(x.size);
                b.close(a);
                a = b.open("co64", 0, 0);
                b.u32(uint32_t(c.size()));
                for (const Chunk& x : c) b.u64(x.offset);
                b.close(a);
            }
        };

        // ---- Pictures ---------------------------------------------------------------------------------------------------

        // BT.709 limited-range NV12 from BGRA, rows [from, to) (even). Plain loops the compiler turns into vector code.
        void bgra_to_nv12(const uint8_t* bgra, int stride, int width, uint8_t* luma, uint8_t* chroma, int from, int to) {
            for (int y = from; y < to; y += 2) {
                const uint8_t* __restrict r0 = bgra + size_t(y) * size_t(stride);
                const uint8_t* __restrict r1 = r0 + stride;
                uint8_t* __restrict y0 = luma + size_t(y) * size_t(width);
                uint8_t* __restrict y1 = y0 + width;
                uint8_t* __restrict uv = chroma + size_t(y / 2) * size_t(width);
                for (int x = 0; x < width; x++) y0[x] = uint8_t((uint16_t(16 * r0[x * 4] + 157 * r0[x * 4 + 1] + 47 * r0[x * 4 + 2] + 128) >> 8) + 16);
                for (int x = 0; x < width; x++) y1[x] = uint8_t((uint16_t(16 * r1[x * 4] + 157 * r1[x * 4 + 1] + 47 * r1[x * 4 + 2] + 128) >> 8) + 16);
                for (int x = 0; x < width / 2; x++) {
                    const int b = (r0[x * 8] + r0[x * 8 + 4] + r1[x * 8] + r1[x * 8 + 4] + 2) >> 2;
                    const int g = (r0[x * 8 + 1] + r0[x * 8 + 5] + r1[x * 8 + 1] + r1[x * 8 + 5] + 2) >> 2;
                    const int r = (r0[x * 8 + 2] + r0[x * 8 + 6] + r1[x * 8 + 2] + r1[x * 8 + 6] + 2) >> 2;
                    uv[x * 2] = uint8_t(((-26 * r - 86 * g + 112 * b + 128) >> 8) + 128);
                    uv[x * 2 + 1] = uint8_t(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);
                }
            }
        }

        int env_int(const char* name, int fallback) {
            const char* v = getenv(name);
            return v != nullptr && v[0] != '\0' ? atoi(v) : fallback;
        }

        // ---- The backend --------------------------------------------------------------------------------------------------

        class SoftBackend : public Backend {
        public:
            ~SoftBackend() override { teardown(); }

            const char* name() const override { return label.c_str(); }
            const char* extension() const override { return ".mp4"; }

            bool open(const Config& c, std::string& error) override {
                config = c;
                if (c.audio_channels != 2) {
                    error = "stereo sound only";
                    return false;
                }
                const bool big = c.width * c.height > 1920 * 1088;
                stride = c.width * 4;
                frame_ticks = std::max(1, vi / std::max(1, c.fps));
                slots = big ? 6 : 8;

                // The worker opens the encoder, so x264's threads are made with its priority (below the game's).
                std::unique_lock lock(m);
                worker = std::thread([this] { run(); });
                wake.wait(lock, [this] { return opened != 0; });
                if (opened < 0) {
                    error = problem;
                    lock.unlock();
                    worker.join();
                    return false;
                }
                return true;
            }

            void push_video_cpu(const uint8_t* bgra, int from_stride, MediaTime pts) override {
                std::vector<uint8_t> buffer;
                {
                    std::lock_guard lock(m);
                    if (closing || broken) return;
                    if (int(frames.size()) + (encoding ? 1 : 0) >= slots) {
                        stat.video_dropped++;
                        return;
                    }
                    if (!spare.empty()) {
                        buffer = std::move(spare.back());
                        spare.pop_back();
                    }
                }
                buffer.resize(size_t(stride) * size_t(config.height));
                if (from_stride == stride) std::memcpy(buffer.data(), bgra, buffer.size());
                else for (int y = 0; y < config.height; y++) std::memcpy(buffer.data() + size_t(y) * size_t(stride), bgra + size_t(y) * size_t(from_stride), size_t(stride));
                std::lock_guard lock(m);
                frames.push_back({std::move(buffer), pts.value * vi / std::max(1, pts.scale)});
                wake.notify_all();
            }

            void push_audio(const float* in, int count, MediaTime pts) override {
                Sound s;
                s.at = pts.value;
                s.pcm.resize(size_t(count) * 2);
                for (size_t i = 0; i < s.pcm.size(); i++) s.pcm[i] = int16_t(std::lround(std::clamp(in[i], -1.0f, 1.0f) * 32767.0f));
                std::lock_guard lock(m);
                if (closing || broken) return;
                if (sounds.size() >= max_audio_queue) {
                    stat.audio_dropped++;
                    return;
                }
                sounds.push_back(std::move(s));
                wake.notify_all();
            }

            Stats stats() const override {
                std::lock_guard lock(m);
                Stats s = stat;
                s.queue_depth = int(frames.size());
                stat.work_max_us = 0;
                return s;
            }

            bool failure(std::string& why) const override {
                std::lock_guard lock(m);
                if (broken) why = problem;
                return broken;
            }

            bool close(MediaTime end, std::string& error) override {
                {
                    std::lock_guard lock(m);
                    closing = true;
                    end_tick = end.value * vi / std::max(1, end.scale);
                    wake.notify_all();
                }
                if (worker.joinable()) worker.join();
                std::lock_guard lock(m);
                if (broken) error = problem;
                return !broken;
            }

        private:
            struct Frame {
                std::vector<uint8_t> bgra;
                int64_t tick;
            };
            struct Sound {
                std::vector<int16_t> pcm;
                int64_t at;
            };

            Config config;
            std::string label = "x264";
            int stride = 0, slots = 8, frame_ticks = 2;

            mutable std::mutex m;
            std::condition_variable wake;
            std::deque<Frame> frames;
            std::deque<Sound> sounds;
            std::vector<std::vector<uint8_t>> spare;
            mutable Stats stat;
            int opened = 0;  // 1 going, -1 couldn't
            bool closing = false, broken = false, encoding = false;
            std::string problem;
            int64_t end_tick = 0;
            std::thread worker;

            // The worker's own from here.
            x264_t* encoder = nullptr;
            std::vector<uint8_t> nv12;
            VO_AUDIO_CODECAPI aac{};
            VO_HANDLE aac_handle = nullptr;
            VO_MEM_OPERATOR aac_memory{};
            Mp4 mp4;
            int64_t first_tick = -1;
            // The encoded frame waiting for the next one's time, which is its length.
            bool have_last = false;
            int64_t last_tick = 0;
            std::vector<uint8_t> last_data;
            bool last_key = false;
            std::vector<int16_t> pcm;  // not yet a whole AAC frame
            int64_t sound_at = 0;      // samples given to the AAC encoder's queue so far, from the clip's time 0

            void teardown() {
                {
                    std::lock_guard lock(m);
                    closing = true;
                    wake.notify_all();
                }
                if (worker.joinable()) worker.join();
            }

            void fail(const std::string& why) {
                std::lock_guard lock(m);
                if (!broken) fprintf(stderr, "[record] FAILED: %s\n", why.c_str());
                broken = true;
                if (problem.empty()) problem = why;
                frames.clear();
                sounds.clear();
            }

            bool start(std::string& error) {
                const bool big = config.width * config.height > 1920 * 1088;
                x264_param_t p;
                const char* preset = getenv("BLITZ_RECORD_PRESET");
                if (preset == nullptr) preset = big ? "superfast" : "veryfast";
                if (x264_param_default_preset(&p, preset, nullptr) < 0) {
                    error = "x264 doesn't know that preset";
                    return false;
                }
                p.i_log_level = X264_LOG_WARNING;
                p.i_width = config.width;
                p.i_height = config.height;
                p.i_csp = X264_CSP_NV12;
                p.i_threads = env_int("BLITZ_RECORD_THREADS", big ? 8 : 4);
                p.b_vfr_input = 1;
                p.i_fps_num = uint32_t(config.fps);
                p.i_fps_den = 1;
                p.i_timebase_num = 1;
                p.i_timebase_den = vi;
                p.i_bframe = 0;
                p.i_keyint_max = config.fps * 2;
                p.b_repeat_headers = 0;
                p.b_annexb = 0;
                p.vui.i_colorprim = p.vui.i_transfer = p.vui.i_colmatrix = 1;
                p.vui.b_fullrange = 0;
                const double pixels = double(config.width) * config.height / (1920.0 * 1080.0);
                if (config.video_kbps > 0) {
                    p.rc.i_rc_method = X264_RC_ABR;
                    p.rc.i_bitrate = config.video_kbps;
                    p.rc.i_vbv_max_bitrate = config.video_kbps * 3 / 2;
                }
                else {
                    p.rc.i_rc_method = X264_RC_CRF;
                    p.rc.f_rf_constant = big ? 22.0f : 20.0f;
                    p.rc.i_vbv_max_bitrate = int(16000 * pixels);  // a ceiling: a busy moment can't run away with the disk
                }
                p.rc.i_vbv_buffer_size = p.rc.i_vbv_max_bitrate * 2;
                x264_param_apply_profile(&p, "high");
                encoder = x264_encoder_open(&p);
                if (encoder == nullptr) {
                    error = "x264 didn't start";
                    return false;
                }
                x264_nal_t* nal = nullptr;
                int count = 0;
                if (x264_encoder_headers(encoder, &nal, &count) < 0) {
                    error = "x264 gave no headers";
                    return false;
                }
                for (int i = 0; i < count; i++) {
                    if (nal[i].i_type == NAL_SPS) mp4.sps.assign(nal[i].p_payload + 4, nal[i].p_payload + nal[i].i_payload);
                    if (nal[i].i_type == NAL_PPS) mp4.pps.assign(nal[i].p_payload + 4, nal[i].p_payload + nal[i].i_payload);
                }
                nv12.resize(size_t(config.width) * size_t(config.height) * 3 / 2);

                voGetAACEncAPI(&aac);
                aac_memory.Alloc = cmnMemAlloc;
                aac_memory.Copy = cmnMemCopy;
                aac_memory.Free = cmnMemFree;
                aac_memory.Set = cmnMemSet;
                aac_memory.Check = cmnMemCheck;
                VO_CODEC_INIT_USERDATA user{};
                user.memflag = VO_IMF_USERMEMOPERATOR;
                user.memData = &aac_memory;
                AACENC_PARAM ap{};
                ap.sampleRate = config.audio_rate;
                ap.bitRate = 192000;
                ap.nChannels = 2;
                ap.adtsUsed = 0;
                if (aac.Init(&aac_handle, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE || aac.SetParam(aac_handle, VO_PID_AAC_ENCPARAM, &ap) != VO_ERR_NONE) {
                    error = "the AAC encoder didn't start";
                    return false;
                }
                char text[96];
                std::snprintf(text, sizeof text, "x264 %s, %d threads", preset, p.i_threads);
                label = text;
                mp4.width = config.width;
                mp4.height = config.height;
                mp4.rate = config.audio_rate;
                return mp4.open(config.path, error);
            }

            void run() {
                std::string error;
                const bool ok = start(error);
                {
                    std::lock_guard lock(m);
                    opened = ok ? 1 : -1;
                    if (!ok) problem = error;
                    wake.notify_all();
                }
                if (ok) {
                    work();
                    finish();
                }
                if (encoder != nullptr) x264_encoder_close(encoder);
                if (aac_handle != nullptr) aac.Uninit(aac_handle);
                encoder = nullptr;
                aac_handle = nullptr;
                mp4.close();
                if (ok) fprintf(stderr, "[record] the disk: %s\n", mp4.disk_report().c_str());
            }

            void work() {
                for (;;) {
                    std::deque<Sound> heard;
                    Frame f;
                    bool have = false;
                    {
                        std::unique_lock lock(m);
                        wake.wait(lock, [this] { return closing || !frames.empty() || (first_tick >= 0 && sounds.size() >= 8); });
                        if (broken) return;
                        if (!frames.empty()) {
                            f = std::move(frames.front());
                            frames.pop_front();
                            have = encoding = true;
                        }
                        else if (closing && (sounds.empty() || first_tick < 0)) return;
                        if (first_tick >= 0 || have) heard.swap(sounds);
                    }
                    if (have) {
                        if (first_tick < 0) first_tick = f.tick;
                        const auto t0 = std::chrono::steady_clock::now();
                        const bool fine = picture(f);
                        const uint64_t us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
                        std::lock_guard lock(m);
                        encoding = false;
                        stat.work_us += us;
                        stat.work_frames++;
                        stat.work_max_us = std::max(stat.work_max_us, us);
                        spare.push_back(std::move(f.bgra));
                        if (!fine) return;
                    }
                    for (Sound& s : heard) sound(s);
                }
            }

            bool picture(const Frame& f) {
                uint8_t* chroma = nv12.data() + size_t(config.width) * size_t(config.height);
                bgra_to_nv12(f.bgra.data(), stride, config.width, nv12.data(), chroma, 0, config.height);
                x264_picture_t in, out;
                x264_picture_init(&in);
                in.img.i_csp = X264_CSP_NV12;
                in.img.i_plane = 2;
                in.img.plane[0] = nv12.data();
                in.img.plane[1] = chroma;
                in.img.i_stride[0] = in.img.i_stride[1] = config.width;
                in.i_pts = f.tick - first_tick;
                return encode(&in, out);
            }

            bool encode(x264_picture_t* in, x264_picture_t& out) {
                x264_nal_t* nal = nullptr;
                int count = 0;
                const int bytes = x264_encoder_encode(encoder, &nal, &count, in, &out);
                if (bytes < 0) {
                    fail("the video encoder stopped");
                    return false;
                }
                if (bytes == 0) return true;
                if (!place(out.i_pts)) return false;
                last_tick = out.i_pts;
                last_key = out.b_keyframe != 0;
                last_data.assign(nal[0].p_payload, nal[0].p_payload + bytes);
                have_last = true;
                return true;
            }

            // The frame before one at next (ticks): its length is known now. A key frame starts a new fragment.
            bool place(int64_t next) {
                if (!have_last) return true;
                have_last = false;
                if (last_key && !mp4.video.part.empty()) {
                    std::string error;
                    if (!mp4.flush(error)) {
                        fail(error);
                        return false;
                    }
                }
                const int64_t ticks = std::max<int64_t>(1, next - last_tick);
                mp4.video.part.push_back({uint32_t(last_data.size()), uint32_t(ticks) * (video_scale / vi), last_key});
                mp4.video.data.insert(mp4.video.data.end(), last_data.begin(), last_data.end());
                std::lock_guard lock(m);
                stat.video_written++;
                return true;
            }

            void sound(const Sound& s) {
                const int64_t origin = first_tick * config.audio_rate / vi;
                int64_t at = s.at - origin;
                size_t skip = 0;
                const size_t count = s.pcm.size() / 2;
                if (at < sound_at) skip = size_t(std::min<int64_t>(sound_at - at, int64_t(count)));  // before time 0, or over what's there
                if (skip == count) return;
                at += int64_t(skip);
                if (at > sound_at) {  // a hole: silence
                    pcm.insert(pcm.end(), size_t(at - sound_at) * 2, 0);
                    sound_at = at;
                }
                pcm.insert(pcm.end(), s.pcm.begin() + ptrdiff_t(skip * 2), s.pcm.end());
                sound_at += int64_t(count - skip);
                squeeze();
            }

            void squeeze() {
                const size_t whole = aac_frame * 2;
                size_t used = 0;
                uint8_t bytes[4096];
                while (pcm.size() - used >= whole) {
                    VO_CODECBUFFER in{}, out{};
                    VO_AUDIO_OUTPUTINFO info{};
                    in.Buffer = (VO_PBYTE)(pcm.data() + used);
                    in.Length = VO_U32(whole * 2);
                    aac.SetInputData(aac_handle, &in);
                    out.Buffer = bytes;
                    out.Length = sizeof bytes;
                    used += whole;
                    if (aac.GetOutputData(aac_handle, &out, &info) != VO_ERR_NONE) {
                        std::lock_guard lock(m);
                        stat.audio_dropped++;
                        out.Length = 0;
                    }
                    mp4.audio.part.push_back({uint32_t(out.Length), aac_frame, true});
                    mp4.audio.data.insert(mp4.audio.data.end(), bytes, bytes + out.Length);
                }
                pcm.erase(pcm.begin(), pcm.begin() + ptrdiff_t(used));
            }

            void finish() {
                {
                    std::lock_guard lock(m);
                    if (broken) return;
                }
                x264_picture_t out;
                while (x264_encoder_delayed_frames(encoder) > 0) {
                    if (!encode(nullptr, out)) return;
                }
                if (have_last && !place(std::max(end_tick - first_tick, last_tick + 1))) return;
                // The sound's last part, and what the AAC encoder still holds.
                pcm.insert(pcm.end(), size_t(aac_delay) * 2, 0);
                pcm.resize((pcm.size() + aac_frame * 2 - 1) / (aac_frame * 2) * (aac_frame * 2), 0);
                squeeze();
                std::string error;
                if (mp4.video.samples.empty() && mp4.video.part.empty()) fail("no picture came");
                else if (!mp4.finish(error) || !mp4.verify(error)) fail(error);
            }
        };
    }

    std::unique_ptr<Backend> make_soft_backend() { return std::make_unique<SoftBackend>(); }
}
