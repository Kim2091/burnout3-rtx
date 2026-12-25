// The 2D stage's overlay for Remix from its two pictures (drawn over black and over grey), and the thread that makes it.
//
// Coverage and colour in one pass: alpha = 255 - diff x 255 / d0 (d0: the empty pixels' difference between the two
// pictures, from a sample of the frame), colour = black x 255 / alpha, both by table. Most of a race's picture is empty:
// empty pixels are recognized four at a time and skipped.
#ifndef B3GFX_REMIX_HUD_H
#define B3GFX_REMIX_HUD_H

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <emmintrin.h>

namespace b3gfx {

// the picture over black as it is, covering everything under it (films, menus, loading screens)
inline void hud_opaque(const std::uint8_t* bk, std::size_t n, std::vector<std::uint8_t>& out) {
    out.assign(bk, bk + n * 4);
    for (std::size_t i = 0; i < n; ++i) out[i * 4 + 3] = 255;
}

class HudComposer {
public:
    void compose(const std::uint8_t* bk, const std::uint8_t* wt, std::size_t n, std::vector<std::uint8_t>& out) {
        int d0 = 0;
        std::size_t at = 0;
        for (std::size_t i = 0; i < n; i += 61) {
            const int d = diff(bk + i * 4, wt + i * 4) / 3;
            if (d > d0) { d0 = d; at = i; }
        }
        if (d0 < 32) { hud_opaque(bk, n, out); return; }   // no empty pixel: the stage covers the whole screen
        tables(d0);
        out.resize(n * 4);
        std::uint8_t* D = out.data();
        const std::uint8_t* A = alpha_.data();
        const std::uint8_t* U = unpremul_.data();
        // an empty pixel: black over black, and over grey the colour of the sampled pixel with the largest difference
        std::uint32_t grey = 0;
        std::memcpy(&grey, wt + at * 4, 4);
        const bool clear = bk[at * 4] == 0 && bk[at * 4 + 1] == 0 && bk[at * 4 + 2] == 0;
        const __m128i rgb = _mm_set1_epi32(0x00FFFFFF), empty = _mm_set1_epi32(int(grey & 0x00FFFFFFu)), zero = _mm_setzero_si128();
        std::size_t i = 0;
        while (i < n) {
            if (clear && i + 4 <= n) {
                const __m128i b = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bk + i * 4)), rgb);
                const __m128i w = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wt + i * 4)), rgb);
                if (_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi32(b, zero), _mm_cmpeq_epi32(w, empty))) == 0xFFFF) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(D + i * 4), zero);
                    i += 4;
                    continue;
                }
            }
            for (const std::size_t end = std::min(n, i + 4); i < end; ++i) {
                const std::uint8_t* B = bk + i * 4;
                const std::uint8_t a = A[diff(B, wt + i * 4) + 765];
                const std::uint8_t* row = U + std::size_t(a) * 256;
                D[i * 4] = row[B[0]];
                D[i * 4 + 1] = row[B[1]];
                D[i * 4 + 2] = row[B[2]];
                D[i * 4 + 3] = a;
            }
        }
    }

private:
    static int diff(const std::uint8_t* b, const std::uint8_t* w) {
        return int(w[0]) - int(b[0]) + int(w[1]) - int(b[1]) + int(w[2]) - int(b[2]);
    }
    void tables(int d0) {
        if (unpremul_.empty()) {
            unpremul_.resize(256 * 256);
            for (int a = 0; a < 256; ++a)
                for (int c = 0; c < 256; ++c) unpremul_[std::size_t(a) * 256 + std::size_t(c)] = a > 0 ? std::uint8_t(std::min(255, c * 255 / a)) : 0;
        }
        if (d0 == d0_) return;
        d0_ = d0;
        alpha_.resize(1531);   // the sum of the three differences (-765..765) -> alpha
        for (int k = -765; k <= 765; ++k) alpha_[std::size_t(k + 765)] = std::uint8_t(std::clamp(255 - (k / 3) * 255 / d0, 0, 255));
    }
    std::vector<std::uint8_t> unpremul_, alpha_;
    int d0_ = -1;
};

// One overlay at a time on a thread of its own. start() with the two pictures' memory, which stays valid until finished()
// is true or finish() returns; take() swaps the result with the caller's buffer (kept for a later overlay).
class HudWorker {
public:
    ~HudWorker() {
        {
            std::lock_guard<std::mutex> lock(m_);
            quit_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    void start(const std::uint8_t* black, const std::uint8_t* grey, std::size_t n, bool opaque) {
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        {
            std::lock_guard<std::mutex> lock(m_);
            black_ = black;
            grey_ = grey;
            n_ = n;
            opaque_ = opaque;
            state_ = kWork;
        }
        cv_.notify_all();
    }
    bool finished() {
        std::lock_guard<std::mutex> lock(m_);
        return state_ == kDone;
    }
    bool take(std::vector<std::uint8_t>& px) {
        std::lock_guard<std::mutex> lock(m_);
        if (state_ != kDone) return false;
        px.swap(out_);
        state_ = kIdle;
        return true;
    }
    // waits for a running overlay and forgets it
    void finish() {
        std::unique_lock<std::mutex> lock(m_);
        cv_.wait(lock, [this] { return state_ != kWork; });
        state_ = kIdle;
    }

private:
    enum State { kIdle, kWork, kDone };
    void run() {
        std::unique_lock<std::mutex> lock(m_);
        while (true) {
            cv_.wait(lock, [this] { return quit_ || state_ == kWork; });
            if (quit_) return;
            lock.unlock();
            if (opaque_) hud_opaque(black_, n_, out_);
            else composer_.compose(black_, grey_, n_, out_);
            lock.lock();
            state_ = kDone;
            cv_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::thread thread_;
    State state_ = kIdle;
    bool quit_ = false, opaque_ = false;
    const std::uint8_t *black_ = nullptr, *grey_ = nullptr;
    std::size_t n_ = 0;
    std::vector<std::uint8_t> out_;
    HudComposer composer_;
};

}   // namespace b3gfx
#endif
