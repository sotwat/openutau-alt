#include "audio_store.h"

#include "hash.h"
#include "log.h"

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <CDSPResampler.h>

#include <bit>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <utility>

namespace bridge {
namespace {

static_assert(std::endian::native == std::endian::little,
              "The wire format is little-endian float32 (PROTOCOL.md §6.1); a big-endian port "
              "has to byte-swap here rather than memcpy.");

constexpr size_t kBytesPerFrame = sizeof(float) * static_cast<size_t>(kWireChannels);

/// Interleaved wire bytes to two channels, no conversion beyond the split.
void Deinterleave(std::span<const uint8_t> pcm, std::vector<float> *left,
                  std::vector<float> *right) {
    size_t frames = pcm.size() / kBytesPerFrame;
    left->resize(frames);
    right->resize(frames);
    for (size_t i = 0; i < frames; i++) {
        float pair[2];
        std::memcpy(pair, pcm.data() + i * kBytesPerFrame, kBytesPerFrame);
        (*left)[i] = pair[0];
        (*right)[i] = pair[1];
    }
}

/// r8brain compensates whole-sample latency internally, so the output starts where the input
/// does and a part stays where the layout put it.
void Resample(double from, double to, std::vector<float> *channel, size_t outFrames) {
    if (channel->empty() || outFrames == 0) {
        channel->assign(outFrames, 0.0f);
        return;
    }
    // The block size, not the clip length: r8brain sizes its internal buffers from this, and a
    // three-minute part would otherwise ask for hundreds of megabytes of scratch. oneshot()
    // feeds the input a block at a time by itself.
    constexpr int kBlockFrames = 4096;
    int block = static_cast<int>(std::min<size_t>(channel->size(), kBlockFrames));
    std::vector<float> converted(outFrames);
    r8b::CDSPResampler24 resampler(from, to, block);
    resampler.oneshot(channel->data(), static_cast<int>(channel->size()), converted.data(),
                      static_cast<int>(outFrames));
    *channel = std::move(converted);
}

}  // namespace

void AudioStore::SetHostSampleRate(double rate) {
    if (rate <= 0.0 || rate == hostRate_) {
        return;
    }
    if (!clips_.empty()) {
        BRIDGE_INFO("Host sample rate is now %.0f Hz; dropping %zu converted clip(s).", rate,
                    clips_.size());
        clips_.clear();
    }
    hostRate_ = rate;
}

bool AudioStore::Holds(const std::string &hash) const {
    return clips_.find(hash) != clips_.end();
}

std::vector<std::string> AudioStore::Missing(const std::vector<PartLayout> &parts) const {
    std::vector<std::string> missing;
    std::unordered_set<std::string> seen;
    for (const PartLayout &part : parts) {
        if (part.audioHash.empty() || Holds(part.audioHash)) {
            continue;
        }
        // Two parts can share a hash — identical audio is stored and pulled once (§6.2).
        if (seen.insert(part.audioHash).second) {
            missing.push_back(part.audioHash);
        }
    }
    return missing;
}

bool AudioStore::Insert(const std::string &hash, const std::vector<uint8_t> &pcm) {
    return InsertAtSourceRate(hash, pcm, kWireRate);
}

bool AudioStore::InsertAtSourceRate(const std::string &hash, std::span<const uint8_t> pcm,
                                    double sourceRate) {
    if (hostRate_ <= 0.0) {
        BRIDGE_WARN("Dropping audio for %s: the host has not reported a sample rate yet.",
                    hash.c_str());
        return false;
    }
    if (pcm.size() % kBytesPerFrame != 0) {
        BRIDGE_WARN("Dropping audio for %s: %zu bytes is not whole stereo float32 frames.",
                    hash.c_str(), pcm.size());
        return false;
    }
    if (sourceRate <= 0.0 || !std::isfinite(sourceRate)) return false;
    std::vector<float> left;
    std::vector<float> right;
    Deinterleave(pcm, &left, &right);
    return InsertDeinterleaved(hash, std::move(left), std::move(right), sourceRate);
}

bool AudioStore::InsertDeinterleaved(const std::string &hash, std::vector<float> left,
                                     std::vector<float> right, double sourceRate) {
    if (hostRate_ <= 0.0) {
        BRIDGE_WARN("Dropping audio for %s: the host has not reported a sample rate yet.",
                    hash.c_str());
        return false;
    }
    if (left.size() != right.size()) {
        return false;
    }
    if (sourceRate <= 0.0 || !std::isfinite(sourceRate)) {
        return false;
    }
    auto clip = std::make_shared<AudioClip>();
    clip->left = std::move(left);
    clip->right = std::move(right);
    if (hostRate_ != sourceRate) {
        // Round up: a fractional last frame still has to be somewhere to go.
        size_t outFrames = static_cast<size_t>(
            std::ceil(static_cast<double>(clip->left.size()) * hostRate_ / sourceRate));
        Resample(sourceRate, hostRate_, &clip->left, outFrames);
        Resample(sourceRate, hostRate_, &clip->right, outFrames);
    }
    clips_[hash] = std::move(clip);
    return true;
}

AudioClipPtr AudioStore::Find(const std::string &hash) const {
    auto found = clips_.find(hash);
    return found == clips_.end() ? nullptr : found->second;
}

void AudioStore::Retain(const std::vector<std::string> &hashes) {
    std::unordered_set<std::string> keep(hashes.begin(), hashes.end());
    for (auto it = clips_.begin(); it != clips_.end();) {
        it = keep.count(it->first) != 0 ? std::next(it) : clips_.erase(it);
    }
}

void AudioStore::Clear() {
    clips_.clear();
}

size_t AudioStore::Bytes() const {
    size_t total = 0;
    for (const auto &entry : clips_) {
        total += entry.second->Bytes();
    }
    return total;
}

namespace {

constexpr uint8_t kCodecVersion = 1;
constexpr uint8_t kClipMonoIdentical = 0x01;
constexpr uint8_t kClipAllSilence = 0x02;

constexpr uint8_t kBlockSilenceRun = 0;
constexpr uint8_t kBlockRaw = 1;
constexpr uint8_t kBlockCompressed = 2;

constexpr uint8_t kStereoMono = 0;
constexpr uint8_t kStereoIndependent = 1;
constexpr uint8_t kStereoMidSide = 2;
constexpr uint8_t kStereoLeftSide = 3;

constexpr uint32_t kModeConstantZero = 0;
constexpr uint32_t kModeExactInt = 1;
constexpr uint32_t kModeFloatGrid = 2;

constexpr size_t kCodecBlockFrames = 2048;
constexpr size_t kMinSilenceRunFrames = 16;
constexpr int kMaxLpcOrder = 12;
constexpr int kMaxPartitionOrder = 4;
constexpr uint32_t kRiceEscapeK = 31;
constexpr uint32_t kMaxRiceQuotient = 64;
constexpr uint32_t kMaxWarmupBits = 26;
constexpr uint32_t kMaxEscapeBits = 30;
constexpr uint32_t kMaxCoefBits = 15;
constexpr uint32_t kMaxEncodedSampleMag = 1u << 24;   // |qL|, |qR| < 2^24
constexpr int64_t kMaxChannelAbs = 1LL << 25;         // |M|, |S|, |L-R| < 2^25
constexpr int64_t kMaxResidualAbs = 1LL << 29;        // ZigZag fits in 30 bits
constexpr int64_t kMaxDecodedIntAbs = 1LL << 26;      // Guard against overflow on decode

constexpr double kPi = 3.14159265358979323846;

inline uint32_t FloatToBits(float f) {
    return std::bit_cast<uint32_t>(f);
}

inline float BitsToFloat(uint32_t u) {
    return std::bit_cast<float>(u);
}

inline void PutU32LE(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline bool ReadU32LE(std::span<const uint8_t> in, size_t &at, uint32_t *out) {
    if (in.size() - at < 4) return false;
    *out = static_cast<uint32_t>(in[at]) |
           (static_cast<uint32_t>(in[at + 1]) << 8) |
           (static_cast<uint32_t>(in[at + 2]) << 16) |
           (static_cast<uint32_t>(in[at + 3]) << 24);
    at += 4;
    return true;
}

inline uint32_t ZigZagEncode(int64_t v) {
    return v >= 0 ? static_cast<uint32_t>(static_cast<uint64_t>(v) << 1)
                  : static_cast<uint32_t>((static_cast<uint64_t>(-(v + 1)) << 1) + 1u);
}

inline int64_t ZigZagDecode(uint64_t zz) {
    return (zz & 1ULL) ? -static_cast<int64_t>((zz >> 1) + 1ULL)
                       : static_cast<int64_t>(zz >> 1);
}

inline int BitWidthU64(uint64_t v) {
    return v == 0 ? 0 : (64 - std::countl_zero(v));
}

class BitWriter {
public:
    explicit BitWriter(std::vector<uint8_t> &buf) : buf_(buf) {}

    void WriteBit(uint32_t bit) {
        acc_ = (acc_ << 1) | (bit & 1u);
        ++bits_;
        if (bits_ == 8) {
            buf_.push_back(static_cast<uint8_t>(acc_));
            acc_ = 0;
            bits_ = 0;
        }
    }

    void WriteBits(uint32_t value, int count) {
        if (count == 0) return;
        for (int i = count - 1; i >= 0; --i) {
            WriteBit((value >> i) & 1u);
        }
    }

    void WriteBitsFast(uint64_t value, int count) {
        if (count == 0) return;
        const uint64_t mask = count == 64 ? ~uint64_t{0} : ((uint64_t{1} << count) - 1u);
        value &= mask;
        acc_ = (acc_ << count) | value;
        bits_ += count;
        while (bits_ >= 8) {
            bits_ -= 8;
            buf_.push_back(static_cast<uint8_t>((acc_ >> bits_) & 0xFFu));
        }
        acc_ &= (uint64_t{1} << bits_) - 1u;
    }

    void WriteSignedBits(int32_t value, int count) {
        const uint64_t mask = (uint64_t{1} << count) - 1u;
        WriteBitsFast(static_cast<uint64_t>(static_cast<int64_t>(value)) & mask, count);
    }

    void WriteUnary(uint32_t q) {
        while (q >= 32) {
            WriteBitsFast(0, 32);
            q -= 32;
        }
        if (q > 0) {
            WriteBitsFast(0, static_cast<int>(q));
        }
        WriteBitsFast(1, 1);
    }

    void Flush() {
        if (bits_ > 0) {
            buf_.push_back(static_cast<uint8_t>((acc_ << (8 - bits_)) & 0xFFu));
            acc_ = 0;
            bits_ = 0;
        }
    }

private:
    std::vector<uint8_t> &buf_;
    uint64_t acc_ = 0;
    int bits_ = 0;
};

class BitReader {
public:
    explicit BitReader(std::span<const uint8_t> data) : data_(data) {}

    bool ReadBit(uint32_t *out) {
        if (bits_ == 0) {
            if (bytePos_ >= data_.size()) return false;
            acc_ = data_[bytePos_++];
            bits_ = 8;
        }
        --bits_;
        *out = static_cast<uint32_t>((acc_ >> bits_) & 1u);
        return true;
    }

    bool ReadBits(int count, uint32_t *out) {
        if (count == 0) {
            *out = 0;
            return true;
        }
        if (count < 0 || count > 32) return false;
        while (bits_ < count) {
            if (bytePos_ >= data_.size()) return false;
            acc_ = (acc_ << 8) | data_[bytePos_++];
            bits_ += 8;
        }
        bits_ -= count;
        const uint64_t mask = count == 32 ? 0xFFFFFFFFULL : ((uint64_t{1} << count) - 1u);
        *out = static_cast<uint32_t>((acc_ >> bits_) & mask);
        acc_ &= (uint64_t{1} << bits_) - 1u;
        return true;
    }

    bool ReadSignedBits(int count, int32_t *out) {
        uint32_t raw = 0;
        if (!ReadBits(count, &raw)) return false;
        const uint32_t signBit = uint32_t{1} << (count - 1);
        if (raw & signBit) {
            const uint32_t extMask = ~((uint32_t{1} << count) - 1u);
            *out = static_cast<int32_t>(raw | extMask);
        } else {
            *out = static_cast<int32_t>(raw);
        }
        return true;
    }

    bool ReadUnary(uint32_t *out, uint64_t maxVal) {
        uint64_t q = 0;
        while (true) {
            uint32_t bit = 0;
            if (!ReadBit(&bit)) return false;
            if (bit != 0) {
                *out = static_cast<uint32_t>(q);
                return true;
            }
            if (q >= maxVal) return false;
            ++q;
        }
    }

    bool FinishAndVerifyPadding() {
        if (bits_ > 0) {
            const uint64_t mask = (uint64_t{1} << bits_) - 1u;
            if ((acc_ & mask) != 0) return false;
            bits_ = 0;
            acc_ = 0;
        }
        return bytePos_ == data_.size();
    }

private:
    std::span<const uint8_t> data_;
    size_t bytePos_ = 0;
    uint64_t acc_ = 0;
    int bits_ = 0;
};

struct ChannelAnalysis {
    bool allZero = true;
    bool exactOk = true;
    bool hasNormal = false;
    bool hasSpecial = false;
    int maxExp = -200;
    int minLsbExp = 200;
    int gridExp = 0;
};

ChannelAnalysis AnalyzeChannel(std::span<const uint32_t> samples) {
    ChannelAnalysis a;
    for (uint32_t u : samples) {
        if (u == 0u) continue;
        a.allZero = false;
        const uint32_t expRaw = (u >> 23) & 0xFFu;
        if (expRaw == 0u || expRaw == 255u) {
            a.exactOk = false;
            a.hasSpecial = true;
            continue;
        }
        a.hasNormal = true;
        const int e = static_cast<int>(expRaw) - 127;
        const uint32_t sig = 0x800000u | (u & 0x7FFFFFu);
        const int tz = std::countr_zero(sig);
        const int lsbExp = e - 23 + tz;
        if (e > a.maxExp) a.maxExp = e;
        if (lsbExp < a.minLsbExp) a.minLsbExp = lsbExp;
    }
    if (a.exactOk && a.hasNormal && (a.maxExp - a.minLsbExp) <= 23) {
        a.gridExp = a.minLsbExp;
    } else {
        a.exactOk = false;
    }
    return a;
}

ChannelAnalysis CombineAnalysis(const ChannelAnalysis &l, const ChannelAnalysis &r) {
    ChannelAnalysis c;
    c.allZero = l.allZero && r.allZero;
    c.hasNormal = l.hasNormal || r.hasNormal;
    c.hasSpecial = l.hasSpecial || r.hasSpecial;
    c.maxExp = std::max(l.maxExp, r.maxExp);
    c.minLsbExp = std::min(l.minLsbExp, r.minLsbExp);
    c.exactOk = l.exactOk && r.exactOk && c.hasNormal && (c.maxExp - c.minLsbExp) <= 23;
    if (c.exactOk) {
        c.gridExp = c.minLsbExp;
    }
    return c;
}

struct EncodedExtra {
    bool hasSpecialZeros = false;
    std::vector<uint8_t> k;     // 0..23 for normal, 0xFF for special, 0xFE for +0.0f
    std::vector<uint32_t> val;  // low bits (k bits) or raw 32-bit special
};

void QuantizeExactInt(std::span<const uint32_t> src, int gridExp, std::vector<int32_t> *dst) {
    dst->resize(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        const uint32_t u = src[i];
        if (u == 0u) {
            (*dst)[i] = 0;
            continue;
        }
        const int e = static_cast<int>((u >> 23) & 0xFFu) - 127;
        const uint32_t sig = 0x800000u | (u & 0x7FFFFFu);
        const int shift = e - 23 - gridExp;
        const uint32_t mag = shift >= 0 ? (sig << shift) : (sig >> (-shift));
        (*dst)[i] = (u & 0x80000000u) ? -static_cast<int32_t>(mag) : static_cast<int32_t>(mag);
    }
}

void QuantizeFloatGrid(std::span<const uint32_t> src, int maxExp,
                       std::vector<int32_t> *dst, EncodedExtra *extra) {
    dst->resize(src.size());
    extra->hasSpecialZeros = false;
    extra->k.resize(src.size());
    extra->val.resize(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        const uint32_t u = src[i];
        if (u == 0u) {
            (*dst)[i] = 0;
            extra->k[i] = 0xFE;
            extra->val[i] = 0;
            continue;
        }
        const uint32_t expRaw = (u >> 23) & 0xFFu;
        const int e = static_cast<int>(expRaw) - 127;
        if (expRaw >= 1u && expRaw <= 254u && e >= maxExp - 23 && e <= maxExp) {
            const int k = maxExp - e;
            const uint32_t sig = 0x800000u | (u & 0x7FFFFFu);
            const uint32_t mag = sig >> k;
            const uint32_t low = k == 0 ? 0u : (sig & ((uint32_t{1} << k) - 1u));
            (*dst)[i] = (u & 0x80000000u) ? -static_cast<int32_t>(mag) : static_cast<int32_t>(mag);
            extra->k[i] = static_cast<uint8_t>(k);
            extra->val[i] = low;
        } else {
            (*dst)[i] = 0;
            extra->hasSpecialZeros = true;
            extra->k[i] = 0xFF;
            extra->val[i] = u;
        }
    }
}

void WriteFloatGridExtra(BitWriter &bw, const EncodedExtra &extra) {
    for (size_t i = 0; i < extra.k.size(); ++i) {
        const uint8_t tag = extra.k[i];
        if (tag == 0xFE) {
            if (extra.hasSpecialZeros) {
                bw.WriteBitsFast(0, 1);
            }
        } else if (tag == 0xFF) {
            bw.WriteBitsFast(1, 1);
            bw.WriteBitsFast(extra.val[i], 32);
        } else if (tag > 0) {
            bw.WriteBitsFast(extra.val[i], static_cast<int>(tag));
        }
    }
}

bool DecodeExactIntSamples(std::span<const int32_t> q, int gridExp, uint32_t *outBits) {
    for (size_t i = 0; i < q.size(); ++i) {
        const int32_t qi = q[i];
        if (qi <= -static_cast<int32_t>(kMaxEncodedSampleMag) ||
            qi >= static_cast<int32_t>(kMaxEncodedSampleMag)) {
            return false;
        }
        if (qi == 0) {
            if (outBits) outBits[i] = 0u;
            continue;
        }
        const uint32_t sign = qi < 0 ? 0x80000000u : 0u;
        const uint32_t mag = static_cast<uint32_t>(qi < 0 ? -qi : qi);
        const int msb = 31 - std::countl_zero(mag);
        const int expRaw = gridExp + msb + 127;
        if (expRaw < 1 || expRaw > 254) return false;
        if (outBits) {
            const uint32_t sig = mag << (23 - msb);
            outBits[i] = sign | (static_cast<uint32_t>(expRaw) << 23) | (sig & 0x7FFFFFu);
        }
    }
    return true;
}

bool DecodeFloatGridSamples(BitReader &br, std::span<const int32_t> q, int maxExp,
                            bool hasSpecialZeros, uint32_t *outBits) {
    for (size_t i = 0; i < q.size(); ++i) {
        const int32_t qi = q[i];
        if (qi <= -static_cast<int32_t>(kMaxEncodedSampleMag) ||
            qi >= static_cast<int32_t>(kMaxEncodedSampleMag)) {
            return false;
        }
        if (qi == 0) {
            if (!hasSpecialZeros) {
                if (outBits) outBits[i] = 0u;
            } else {
                uint32_t isSpecial = 0;
                if (!br.ReadBit(&isSpecial)) return false;
                if (isSpecial == 0) {
                    if (outBits) outBits[i] = 0u;
                } else {
                    uint32_t raw = 0;
                    if (!br.ReadBits(32, &raw)) return false;
                    if (outBits) outBits[i] = raw;
                }
            }
            continue;
        }
        const uint32_t sign = qi < 0 ? 0x80000000u : 0u;
        const uint32_t mag = static_cast<uint32_t>(qi < 0 ? -qi : qi);
        const int msb = 31 - std::countl_zero(mag);
        const int k = 23 - msb;
        const int expRaw = maxExp - k + 127;
        if (expRaw < 1 || expRaw > 254) return false;
        uint32_t low = 0;
        if (!br.ReadBits(k, &low)) return false;
        if (outBits) {
            const uint32_t sig = (mag << k) | low;
            outBits[i] = sign | (static_cast<uint32_t>(expRaw) << 23) | (sig & 0x7FFFFFu);
        }
    }
    return true;
}

inline int64_t PredictFixed(int order, const int32_t *q, size_t i) {
    switch (order) {
        case 0: return 0;
        case 1: return static_cast<int64_t>(q[i - 1]);
        case 2: return 2LL * q[i - 1] - q[i - 2];
        case 3: return 3LL * q[i - 1] - 3LL * q[i - 2] + q[i - 3];
        case 4: return 4LL * q[i - 1] - 6LL * q[i - 2] + 4LL * q[i - 3] - q[i - 4];
        default: return 0;
    }
}

struct PredictorCandidate {
    bool isLpc = false;
    int order = 0;
    int qlpShift = 0;
    int coefBits = 0;
    std::array<int32_t, kMaxLpcOrder> coef{};
    int partOrder = 0;
    std::array<uint32_t, (1u << kMaxPartitionOrder)> riceK{};
    std::array<uint32_t, (1u << kMaxPartitionOrder)> escBits{};
    uint64_t totalBits = std::numeric_limits<uint64_t>::max();
};

bool EvaluateResiduals(std::span<const uint32_t> zz, int headerBits, PredictorCandidate *cand) {
    const size_t m = zz.size();
    if (m == 0) {
        cand->partOrder = 0;
        cand->totalBits = static_cast<uint64_t>(headerBits);
        return true;
    }
    static constexpr int kTryPartOrders[] = {0, 2, 3};
    bool found = false;
    cand->totalBits = std::numeric_limits<uint64_t>::max();
    for (int po : kTryPartOrders) {
        const size_t pCount = size_t{1} << po;
        if (pCount > m) continue;
        uint64_t bits = static_cast<uint64_t>(headerBits) + 3u;
        const size_t baseLen = m / pCount;
        const size_t remLen = m % pCount;
        std::array<uint32_t, (1u << kMaxPartitionOrder)> trialK{};
        std::array<uint32_t, (1u << kMaxPartitionOrder)> trialEsc{};
        size_t off = 0;
        for (size_t p = 0; p < pCount; ++p) {
            const size_t cnt = baseLen + (p < remLen ? 1u : 0u);
            uint64_t sum = 0;
            uint32_t maxVal = 0;
            for (size_t i = 0; i < cnt; ++i) {
                const uint32_t v = zz[off + i];
                sum += v;
                if (v > maxVal) maxVal = v;
            }
            const uint32_t esc = static_cast<uint32_t>(BitWidthU64(maxVal));
            uint64_t bestPartBits = 5u + 5u + static_cast<uint64_t>(cnt) * esc;
            uint32_t bestK = kRiceEscapeK;
            if (maxVal > 0) {
                const uint64_t mean = sum / cnt;
                int k0 = BitWidthU64(mean);
                for (int k = std::max(0, k0 - 1); k <= std::min(30, k0 + 2); ++k) {
                    if ((maxVal >> k) > kMaxRiceQuotient) continue;
                    uint64_t pb = 5u + static_cast<uint64_t>(cnt) * static_cast<uint64_t>(k + 1);
                    for (size_t i = 0; i < cnt; ++i) {
                        pb += zz[off + i] >> k;
                    }
                    if (pb < bestPartBits) {
                        bestPartBits = pb;
                        bestK = static_cast<uint32_t>(k);
                    }
                }
                if (bestK == kRiceEscapeK) {
                    // Ensure even if mean underestimated maxVal, we still check the min safe k.
                    int minSafeK = 0;
                    while (minSafeK < 30 && (maxVal >> minSafeK) > kMaxRiceQuotient) {
                        ++minSafeK;
                    }
                    uint64_t pb = 5u + static_cast<uint64_t>(cnt) * static_cast<uint64_t>(minSafeK + 1);
                    for (size_t i = 0; i < cnt; ++i) {
                        pb += zz[off + i] >> minSafeK;
                    }
                    if (pb < bestPartBits) {
                        bestPartBits = pb;
                        bestK = static_cast<uint32_t>(minSafeK);
                    }
                }
            }
            trialK[p] = bestK;
            trialEsc[p] = esc;
            bits += bestPartBits;
            off += cnt;
        }
        if (bits < cand->totalBits) {
            cand->totalBits = bits;
            cand->partOrder = po;
            cand->riceK = trialK;
            cand->escBits = trialEsc;
            found = true;
        }
    }
    return found;
}

bool ComputeLpcCandidates(const std::vector<int32_t> &q,
                          std::vector<PredictorCandidate> *out) {
    const size_t n = q.size();
    if (n < 32) return false;
    std::vector<double> win(n);
    const double denom = static_cast<double>(n - 1);
    for (size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / denom);
        win[i] = static_cast<double>(q[i]) * w;
    }
    std::array<double, kMaxLpcOrder + 1> r{};
    for (int lag = 0; lag <= kMaxLpcOrder; ++lag) {
        double s = 0.0;
        for (size_t i = static_cast<size_t>(lag); i < n; ++i) {
            s += win[i] * win[i - static_cast<size_t>(lag)];
        }
        r[lag] = s;
    }
    if (!(r[0] > 0.0) || !std::isfinite(r[0])) return false;

    std::array<double, kMaxLpcOrder + 1> a{};
    std::array<std::array<double, kMaxLpcOrder>, 2> savedCoefs{};
    std::array<int, 2> savedOrders = {0, 0};
    double err = r[0];
    for (int i = 1; i <= kMaxLpcOrder; ++i) {
        double acc = r[i];
        for (int j = 1; j < i; ++j) {
            acc -= a[j] * r[i - j];
        }
        const double k = acc / err;
        if (!std::isfinite(k) || std::fabs(k) >= 0.9999) break;
        std::array<double, kMaxLpcOrder + 1> next = a;
        next[i] = k;
        for (int j = 1; j < i; ++j) {
            next[j] = a[j] - k * a[i - j];
        }
        a = next;
        err *= (1.0 - k * k);
        if (i == 8) {
            savedOrders[0] = 8;
            for (int j = 0; j < 8; ++j) savedCoefs[0][j] = a[j + 1];
        } else if (i == 12) {
            savedOrders[1] = 12;
            for (int j = 0; j < 12; ++j) savedCoefs[1][j] = a[j + 1];
        }
        if (!(err > 1e-12 * r[0])) break;
    }
    bool added = false;
    for (int idx = 0; idx < 2; ++idx) {
        const int order = savedOrders[idx];
        if (order <= 0 || static_cast<size_t>(order) >= n) continue;
        double maxAbs = 0.0;
        for (int j = 0; j < order; ++j) {
            maxAbs = std::max(maxAbs, std::fabs(savedCoefs[idx][j]));
        }
        if (!(maxAbs > 0.0) || !std::isfinite(maxAbs)) continue;
        // Scale largest coefficient into signed 12-bit range (coefBits <= 15).
        int qlpShift = 10;
        const double targetMax = 16383.0;
        while (qlpShift < 15 && maxAbs * static_cast<double>(1 << (qlpShift + 1)) <= targetMax) {
            ++qlpShift;
        }
        while (qlpShift > 0 && maxAbs * static_cast<double>(1 << qlpShift) > targetMax) {
            --qlpShift;
        }
        PredictorCandidate cand;
        cand.isLpc = true;
        cand.order = order;
        cand.qlpShift = qlpShift;
        int32_t maxQ = 0;
        bool nonZero = false;
        const double scale = static_cast<double>(1 << qlpShift);
        for (int j = 0; j < order; ++j) {
            const int32_t qc = static_cast<int32_t>(std::llround(savedCoefs[idx][j] * scale));
            cand.coef[j] = qc;
            if (qc != 0) nonZero = true;
            maxQ = std::max(maxQ, std::abs(qc));
        }
        if (!nonZero) continue;
        int cb = BitWidthU64(static_cast<uint64_t>(maxQ)) + 1;
        cb = std::clamp(cb, 1, static_cast<int>(kMaxCoefBits));
        cand.coefBits = cb;
        out->push_back(cand);
        added = true;
    }
    return added;
}

uint64_t EncodeIntSequence(BitWriter &bw, const std::vector<int32_t> &q, bool emit) {
    const size_t n = q.size();
    std::vector<PredictorCandidate> cands;
    cands.reserve(7);
    for (int order = 0; order <= 4; ++order) {
        if (static_cast<size_t>(order) <= n) {
            PredictorCandidate c;
            c.isLpc = false;
            c.order = order;
            cands.push_back(c);
        }
    }
    ComputeLpcCandidates(q, &cands);

    std::vector<uint32_t> zzBuf;
    std::vector<uint32_t> bestZz;
    PredictorCandidate best;
    int bestWarmupBits = 0;

    for (PredictorCandidate &cand : cands) {
        uint32_t maxWarmZz = 0;
        for (int i = 0; i < cand.order; ++i) {
            maxWarmZz = std::max(maxWarmZz, ZigZagEncode(q[i]));
        }
        const int warmupBits = cand.order > 0 ? BitWidthU64(maxWarmZz) : 0;
        if (warmupBits > static_cast<int>(kMaxWarmupBits)) continue;

        int headerBits = 3;
        if (cand.isLpc) {
            headerBits += 4 + 4 + 4 + cand.order * cand.coefBits;
        }
        if (cand.order > 0) {
            headerBits += 5 + cand.order * warmupBits;
        }

        const size_t m = n - static_cast<size_t>(cand.order);
        zzBuf.resize(m);
        bool ok = true;
        for (size_t i = static_cast<size_t>(cand.order); i < n; ++i) {
            int64_t pred = 0;
            if (cand.isLpc) {
                int64_t acc = 0;
                for (int j = 0; j < cand.order; ++j) {
                    acc += static_cast<int64_t>(cand.coef[j]) * q[i - 1 - static_cast<size_t>(j)];
                }
                pred = acc >> cand.qlpShift;
            } else {
                pred = PredictFixed(cand.order, q.data(), i);
            }
            const int64_t res = static_cast<int64_t>(q[i]) - pred;
            if (res <= -kMaxResidualAbs || res >= kMaxResidualAbs) {
                ok = false;
                break;
            }
            zzBuf[i - static_cast<size_t>(cand.order)] = ZigZagEncode(res);
        }
        if (!ok) continue;
        if (EvaluateResiduals(zzBuf, headerBits, &cand) && cand.totalBits < best.totalBits) {
            best = cand;
            bestWarmupBits = warmupBits;
            bestZz.swap(zzBuf);
        }
    }

    if (!emit) return best.totalBits;

    if (!best.isLpc) {
        bw.WriteBitsFast(static_cast<uint64_t>(best.order), 3);
    } else {
        bw.WriteBitsFast(5u, 3);
        bw.WriteBitsFast(static_cast<uint64_t>(best.order - 1), 4);
        bw.WriteBitsFast(static_cast<uint64_t>(best.qlpShift), 4);
        bw.WriteBitsFast(static_cast<uint64_t>(best.coefBits), 4);
        for (int j = 0; j < best.order; ++j) {
            bw.WriteSignedBits(best.coef[j], best.coefBits);
        }
    }
    if (best.order > 0) {
        bw.WriteBitsFast(static_cast<uint64_t>(bestWarmupBits), 5);
        if (bestWarmupBits > 0) {
            for (int i = 0; i < best.order; ++i) {
                bw.WriteBitsFast(ZigZagEncode(q[i]), bestWarmupBits);
            }
        }
    }
    const size_t m = bestZz.size();
    if (m > 0) {
        bw.WriteBitsFast(static_cast<uint64_t>(best.partOrder), 3);
        const size_t pCount = size_t{1} << best.partOrder;
        const size_t baseLen = m / pCount;
        const size_t remLen = m % pCount;
        size_t off = 0;
        for (size_t p = 0; p < pCount; ++p) {
            const size_t cnt = baseLen + (p < remLen ? 1u : 0u);
            const uint32_t k = best.riceK[p];
            bw.WriteBitsFast(k, 5);
            if (k == kRiceEscapeK) {
                const uint32_t esc = best.escBits[p];
                bw.WriteBitsFast(esc, 5);
                if (esc > 0) {
                    for (size_t i = 0; i < cnt; ++i) {
                        bw.WriteBitsFast(bestZz[off + i], static_cast<int>(esc));
                    }
                }
            } else {
                const uint32_t remMask = k == 0 ? 0u : ((uint32_t{1} << k) - 1u);
                for (size_t i = 0; i < cnt; ++i) {
                    const uint32_t v = bestZz[off + i];
                    bw.WriteUnary(v >> k);
                    if (k > 0) {
                        bw.WriteBitsFast(v & remMask, static_cast<int>(k));
                    }
                }
            }
            off += cnt;
        }
    }
    return best.totalBits;
}

bool DecodeIntSequence(BitReader &br, size_t n, int32_t *q) {
    uint32_t predType = 0;
    if (!br.ReadBits(3, &predType)) return false;
    bool isLpc = false;
    int order = 0;
    int qlpShift = 0;
    std::array<int32_t, kMaxLpcOrder> coef{};
    if (predType <= 4u) {
        order = static_cast<int>(predType);
        if (static_cast<size_t>(order) > n) return false;
    } else if (predType == 5u) {
        isLpc = true;
        uint32_t orderMinus1 = 0;
        uint32_t shiftRaw = 0;
        uint32_t coefBits = 0;
        if (!br.ReadBits(4, &orderMinus1) || !br.ReadBits(4, &shiftRaw) ||
            !br.ReadBits(4, &coefBits)) {
            return false;
        }
        order = static_cast<int>(orderMinus1) + 1;
        qlpShift = static_cast<int>(shiftRaw);
        if (order < 1 || order > kMaxLpcOrder || static_cast<size_t>(order) > n) return false;
        if (coefBits < 1u || coefBits > kMaxCoefBits) return false;
        for (int j = 0; j < order; ++j) {
            if (!br.ReadSignedBits(static_cast<int>(coefBits), &coef[j])) return false;
        }
    } else {
        return false;
    }

    if (order > 0) {
        uint32_t warmupBits = 0;
        if (!br.ReadBits(5, &warmupBits) || warmupBits > kMaxWarmupBits) return false;
        for (int i = 0; i < order; ++i) {
            if (warmupBits == 0) {
                q[i] = 0;
            } else {
                uint32_t zz = 0;
                if (!br.ReadBits(static_cast<int>(warmupBits), &zz)) return false;
                const int64_t val = ZigZagDecode(zz);
                if (val <= -kMaxChannelAbs || val >= kMaxChannelAbs) return false;
                q[i] = static_cast<int32_t>(val);
            }
        }
    }

    const size_t m = n - static_cast<size_t>(order);
    if (m == 0) return true;

    uint32_t partOrder = 0;
    if (!br.ReadBits(3, &partOrder) || partOrder > static_cast<uint32_t>(kMaxPartitionOrder)) {
        return false;
    }
    const size_t pCount = size_t{1} << partOrder;
    if (pCount > m) return false;
    const size_t baseLen = m / pCount;
    const size_t remLen = m % pCount;
    size_t idx = static_cast<size_t>(order);
    for (size_t p = 0; p < pCount; ++p) {
        const size_t cnt = baseLen + (p < remLen ? 1u : 0u);
        uint32_t riceK = 0;
        if (!br.ReadBits(5, &riceK)) return false;
        if (riceK == kRiceEscapeK) {
            uint32_t escBits = 0;
            if (!br.ReadBits(5, &escBits) || escBits > kMaxEscapeBits) return false;
            for (size_t s = 0; s < cnt; ++s, ++idx) {
                int64_t r = 0;
                if (escBits > 0) {
                    uint32_t zz = 0;
                    if (!br.ReadBits(static_cast<int>(escBits), &zz)) return false;
                    r = ZigZagDecode(zz);
                }
                int64_t pred = 0;
                if (isLpc) {
                    int64_t acc = 0;
                    for (int j = 0; j < order; ++j) {
                        acc += static_cast<int64_t>(coef[j]) * q[idx - 1 - static_cast<size_t>(j)];
                    }
                    pred = acc >> qlpShift;
                } else {
                    pred = PredictFixed(order, q, idx);
                }
                const int64_t val = pred + r;
                if (val <= -kMaxDecodedIntAbs || val >= kMaxDecodedIntAbs) return false;
                q[idx] = static_cast<int32_t>(val);
            }
        } else {
            const uint64_t maxQuot = 0xFFFFFFFFULL >> riceK;
            for (size_t s = 0; s < cnt; ++s, ++idx) {
                uint32_t quot = 0;
                uint32_t rem = 0;
                if (!br.ReadUnary(&quot, maxQuot) ||
                    !br.ReadBits(static_cast<int>(riceK), &rem)) {
                    return false;
                }
                const uint64_t zz = (static_cast<uint64_t>(quot) << riceK) | rem;
                const int64_t r = ZigZagDecode(zz);
                int64_t pred = 0;
                if (isLpc) {
                    int64_t acc = 0;
                    for (int j = 0; j < order; ++j) {
                        acc += static_cast<int64_t>(coef[j]) * q[idx - 1 - static_cast<size_t>(j)];
                    }
                    pred = acc >> qlpShift;
                } else {
                    pred = PredictFixed(order, q, idx);
                }
                const int64_t val = pred + r;
                if (val <= -kMaxDecodedIntAbs || val >= kMaxDecodedIntAbs) return false;
                q[idx] = static_cast<int32_t>(val);
            }
        }
    }
    return true;
}

bool EncodeSingleChannelPayload(BitWriter &bw, std::span<const uint32_t> bits,
                                const ChannelAnalysis &a) {
    if (a.allZero) {
        bw.WriteBitsFast(kModeConstantZero, 2);
        return true;
    }
    std::vector<int32_t> q;
    if (a.exactOk) {
        bw.WriteBitsFast(kModeExactInt, 2);
        bw.WriteBitsFast(static_cast<uint64_t>(a.gridExp + 150), 9);
        QuantizeExactInt(bits, a.gridExp, &q);
        EncodeIntSequence(bw, q, true);
        return true;
    }
    if (!a.hasNormal) return false;
    bw.WriteBitsFast(kModeFloatGrid, 2);
    bw.WriteBitsFast(static_cast<uint64_t>(a.maxExp + 126), 8);
    EncodedExtra extra;
    QuantizeFloatGrid(bits, a.maxExp, &q, &extra);
    bw.WriteBitsFast(extra.hasSpecialZeros ? 1u : 0u, 1);
    EncodeIntSequence(bw, q, true);
    WriteFloatGridExtra(bw, extra);
    return true;
}

bool TryEncodeCoupledPayload(std::span<const uint32_t> left, std::span<const uint32_t> right,
                             const ChannelAnalysis &aL, const ChannelAnalysis &aR,
                             bool midSide, std::vector<uint8_t> *payload) {
    const ChannelAnalysis comb = CombineAnalysis(aL, aR);
    uint32_t mode = kModeFloatGrid;
    int sharedExp = 0;
    std::vector<int32_t> qL;
    std::vector<int32_t> qR;
    EncodedExtra exL;
    EncodedExtra exR;
    if (comb.exactOk) {
        mode = kModeExactInt;
        sharedExp = comb.gridExp;
        QuantizeExactInt(left, sharedExp, &qL);
        QuantizeExactInt(right, sharedExp, &qR);
    } else if (aL.hasNormal && aR.hasNormal && std::abs(aL.maxExp - aR.maxExp) <= 2) {
        mode = kModeFloatGrid;
        sharedExp = std::max(aL.maxExp, aR.maxExp);
        QuantizeFloatGrid(left, sharedExp, &qL, &exL);
        QuantizeFloatGrid(right, sharedExp, &qR, &exR);
    } else {
        return false;
    }

    const size_t n = left.size();
    std::vector<int32_t> ch0(n);
    std::vector<int32_t> ch1(n);
    for (size_t i = 0; i < n; ++i) {
        const int64_t l = qL[i];
        const int64_t r = qR[i];
        const int64_t s = l - r;
        const int64_t c0 = midSide ? ((l + r) >> 1) : l;
        if (c0 <= -kMaxChannelAbs || c0 >= kMaxChannelAbs ||
            s <= -kMaxChannelAbs || s >= kMaxChannelAbs) {
            return false;
        }
        ch0[i] = static_cast<int32_t>(c0);
        ch1[i] = static_cast<int32_t>(s);
    }

    payload->clear();
    BitWriter bw(*payload);
    bw.WriteBitsFast(mode, 2);
    if (mode == kModeExactInt) {
        bw.WriteBitsFast(static_cast<uint64_t>(sharedExp + 150), 9);
    } else {
        bw.WriteBitsFast(static_cast<uint64_t>(sharedExp + 126), 8);
        bw.WriteBitsFast(exL.hasSpecialZeros ? 1u : 0u, 1);
        bw.WriteBitsFast(exR.hasSpecialZeros ? 1u : 0u, 1);
    }
    EncodeIntSequence(bw, ch0, true);
    EncodeIntSequence(bw, ch1, true);
    if (mode == kModeFloatGrid) {
        WriteFloatGridExtra(bw, exL);
        WriteFloatGridExtra(bw, exR);
    }
    bw.Flush();
    return true;
}

bool DecodeSingleChannelPayload(BitReader &br, size_t n, int32_t *qScratch, uint32_t *outBits) {
    uint32_t mode = 0;
    if (!br.ReadBits(2, &mode)) return false;
    if (mode == kModeConstantZero) {
        if (outBits) {
            std::memset(outBits, 0, n * sizeof(uint32_t));
        }
        return true;
    }
    if (mode == kModeExactInt) {
        uint32_t expRaw = 0;
        if (!br.ReadBits(9, &expRaw) || expRaw > 277u) return false;
        const int gridExp = static_cast<int>(expRaw) - 150;
        if (gridExp < -149 || gridExp > 127) return false;
        if (!DecodeIntSequence(br, n, qScratch)) return false;
        return DecodeExactIntSamples(std::span<const int32_t>(qScratch, n), gridExp, outBits);
    }
    if (mode == kModeFloatGrid) {
        uint32_t expRaw = 0;
        uint32_t hasSpecial = 0;
        if (!br.ReadBits(8, &expRaw) || expRaw > 253u || !br.ReadBit(&hasSpecial)) return false;
        const int maxExp = static_cast<int>(expRaw) - 126;
        if (!DecodeIntSequence(br, n, qScratch)) return false;
        return DecodeFloatGridSamples(br, std::span<const int32_t>(qScratch, n), maxExp,
                                      hasSpecial != 0, outBits);
    }
    return false;
}

template <bool Emit>
bool DecodeClipInternal(std::span<const uint8_t> encoded, size_t expectedFrames,
                        std::vector<float> *left, std::vector<float> *right) {
    if (encoded.size() < 2) return false;
    if (encoded[0] != kCodecVersion) return false;
    const uint8_t flags = encoded[1];
    if ((flags & ~(kClipMonoIdentical | kClipAllSilence)) != 0) return false;
    if ((flags & kClipAllSilence) != 0) {
        if (flags != kClipAllSilence || encoded.size() != 2) return false;
        if constexpr (Emit) {
            left->assign(expectedFrames, 0.0f);
            right->assign(expectedFrames, 0.0f);
        }
        return true;
    }
    if (expectedFrames == 0) return false;
    const bool clipMono = (flags & kClipMonoIdentical) != 0;

    if constexpr (Emit) {
        left->resize(expectedFrames);
        right->resize(expectedFrames);
    }

    std::vector<int32_t> q0(kCodecBlockFrames);
    std::vector<int32_t> q1(kCodecBlockFrames);
    std::vector<uint32_t> rawL;
    std::vector<uint32_t> rawR;
    if constexpr (Emit) {
        rawL.resize(kCodecBlockFrames);
        rawR.resize(kCodecBlockFrames);
    }

    size_t at = 2;
    size_t pos = 0;
    while (pos < expectedFrames) {
        if (at >= encoded.size()) return false;
        const uint8_t blockType = encoded[at++];
        if (blockType == kBlockSilenceRun) {
            uint32_t runFrames = 0;
            if (!ReadU32LE(encoded, at, &runFrames)) return false;
            if (runFrames == 0 || runFrames > expectedFrames - pos) return false;
            if constexpr (Emit) {
                std::memset(left->data() + pos, 0, static_cast<size_t>(runFrames) * sizeof(float));
                std::memset(right->data() + pos, 0, static_cast<size_t>(runFrames) * sizeof(float));
            }
            pos += runFrames;
            continue;
        }
        const size_t n = std::min(kCodecBlockFrames, expectedFrames - pos);
        if (blockType == kBlockRaw) {
            const size_t chBytes = n * sizeof(uint32_t);
            const size_t blockBytes = clipMono ? chBytes : (chBytes * 2);
            if (encoded.size() - at < blockBytes) return false;
            if constexpr (Emit) {
                std::memcpy(left->data() + pos, encoded.data() + at, chBytes);
                if (clipMono) {
                    std::memcpy(right->data() + pos, encoded.data() + at, chBytes);
                } else {
                    std::memcpy(right->data() + pos, encoded.data() + at + chBytes, chBytes);
                }
            }
            at += blockBytes;
            pos += n;
            continue;
        }
        if (blockType == kBlockCompressed) {
            if (at >= encoded.size()) return false;
            const uint8_t stereoMode = encoded[at++];
            uint32_t payloadBytes = 0;
            if (!ReadU32LE(encoded, at, &payloadBytes)) return false;
            if (payloadBytes == 0 || payloadBytes > encoded.size() - at) return false;
            const auto payload = encoded.subspan(at, payloadBytes);
            at += payloadBytes;
            BitReader br(payload);

            uint32_t *outL = nullptr;
            uint32_t *outR = nullptr;
            if constexpr (Emit) {
                outL = rawL.data();
                outR = rawR.data();
            }

            if (stereoMode == kStereoMono) {
                if (!DecodeSingleChannelPayload(br, n, q0.data(), outL)) return false;
                if constexpr (Emit) {
                    std::memcpy(left->data() + pos, outL, n * sizeof(float));
                    std::memcpy(right->data() + pos, outL, n * sizeof(float));
                }
            } else if (stereoMode == kStereoIndependent) {
                if (clipMono) return false;
                if (!DecodeSingleChannelPayload(br, n, q0.data(), outL)) return false;
                if (!DecodeSingleChannelPayload(br, n, q1.data(), outR)) return false;
                if constexpr (Emit) {
                    std::memcpy(left->data() + pos, outL, n * sizeof(float));
                    std::memcpy(right->data() + pos, outR, n * sizeof(float));
                }
            } else if (stereoMode == kStereoMidSide || stereoMode == kStereoLeftSide) {
                if (clipMono) return false;
                uint32_t mode = 0;
                if (!br.ReadBits(2, &mode)) return false;
                if (mode != kModeExactInt && mode != kModeFloatGrid) return false;
                int sharedExp = 0;
                bool hasSpecialL = false;
                bool hasSpecialR = false;
                if (mode == kModeExactInt) {
                    uint32_t expRaw = 0;
                    if (!br.ReadBits(9, &expRaw) || expRaw > 277u) return false;
                    sharedExp = static_cast<int>(expRaw) - 150;
                    if (sharedExp < -149 || sharedExp > 127) return false;
                } else {
                    uint32_t expRaw = 0;
                    uint32_t sL = 0;
                    uint32_t sR = 0;
                    if (!br.ReadBits(8, &expRaw) || expRaw > 253u ||
                        !br.ReadBit(&sL) || !br.ReadBit(&sR)) {
                        return false;
                    }
                    sharedExp = static_cast<int>(expRaw) - 126;
                    hasSpecialL = sL != 0;
                    hasSpecialR = sR != 0;
                }
                if (!DecodeIntSequence(br, n, q0.data()) ||
                    !DecodeIntSequence(br, n, q1.data())) {
                    return false;
                }
                for (size_t i = 0; i < n; ++i) {
                    int64_t l = 0;
                    int64_t r = 0;
                    if (stereoMode == kStereoMidSide) {
                        const int64_t m = q0[i];
                        const int64_t s = q1[i];
                        const int64_t sum = (m << 1) | (s & 1);
                        l = (sum + s) >> 1;
                        r = (sum - s) >> 1;
                    } else {
                        l = q0[i];
                        r = l - q1[i];
                    }
                    if (l <= -static_cast<int64_t>(kMaxEncodedSampleMag) ||
                        l >= static_cast<int64_t>(kMaxEncodedSampleMag) ||
                        r <= -static_cast<int64_t>(kMaxEncodedSampleMag) ||
                        r >= static_cast<int64_t>(kMaxEncodedSampleMag)) {
                        return false;
                    }
                    q0[i] = static_cast<int32_t>(l);
                    q1[i] = static_cast<int32_t>(r);
                }
                if (mode == kModeExactInt) {
                    if (!DecodeExactIntSamples(std::span<const int32_t>(q0.data(), n),
                                               sharedExp, outL) ||
                        !DecodeExactIntSamples(std::span<const int32_t>(q1.data(), n),
                                               sharedExp, outR)) {
                        return false;
                    }
                } else {
                    if (!DecodeFloatGridSamples(br, std::span<const int32_t>(q0.data(), n),
                                                sharedExp, hasSpecialL, outL) ||
                        !DecodeFloatGridSamples(br, std::span<const int32_t>(q1.data(), n),
                                                sharedExp, hasSpecialR, outR)) {
                        return false;
                    }
                }
                if constexpr (Emit) {
                    std::memcpy(left->data() + pos, outL, n * sizeof(float));
                    std::memcpy(right->data() + pos, outR, n * sizeof(float));
                }
            } else {
                return false;
            }
            if (!br.FinishAndVerifyPadding()) return false;
            pos += n;
            continue;
        }
        return false;
    }
    return pos == expectedFrames && at == encoded.size();
}

}  // namespace

bool EncodeAudioClip(const AudioClip &clip, std::vector<uint8_t> *out, size_t maxOutputBytes) {
    if (out == nullptr || clip.left.size() != clip.right.size()) return false;
    out->clear();
    if (maxOutputBytes < 2) return false;

    const size_t frames = clip.left.size();
    bool allSilence = true;
    bool clipMono = true;
    for (size_t i = 0; i < frames; ++i) {
        const uint32_t l = FloatToBits(clip.left[i]);
        const uint32_t r = FloatToBits(clip.right[i]);
        if (l != 0u || r != 0u) allSilence = false;
        if (l != r) clipMono = false;
        if (!allSilence && !clipMono) break;
    }

    if (frames == 0 || allSilence) {
        out->push_back(kCodecVersion);
        out->push_back(kClipAllSilence);
        return true;
    }

    out->push_back(kCodecVersion);
    out->push_back(clipMono ? kClipMonoIdentical : 0);

    std::vector<uint32_t> bitsL(kCodecBlockFrames);
    std::vector<uint32_t> bitsR(kCodecBlockFrames);
    std::vector<uint8_t> bestPayload;
    std::vector<uint8_t> trialPayload;

    size_t pos = 0;
    while (pos < frames) {
        // Check for a silence run of at least kMinSilenceRunFrames exact +0.0f stereo frames.
        size_t silenceRun = 0;
        while (pos + silenceRun < frames &&
               FloatToBits(clip.left[pos + silenceRun]) == 0u &&
               FloatToBits(clip.right[pos + silenceRun]) == 0u) {
            ++silenceRun;
        }
        if (silenceRun >= kMinSilenceRunFrames) {
            if (out->size() + 5 > maxOutputBytes) return false;
            const uint32_t runU32 = static_cast<uint32_t>(
                std::min<size_t>(silenceRun, std::numeric_limits<uint32_t>::max()));
            out->push_back(kBlockSilenceRun);
            PutU32LE(*out, runU32);
            pos += runU32;
            continue;
        }

        const size_t n = std::min(kCodecBlockFrames, frames - pos);
        bitsL.resize(n);
        bitsR.resize(n);
        bool blockMono = true;
        for (size_t i = 0; i < n; ++i) {
            const uint32_t l = FloatToBits(clip.left[pos + i]);
            const uint32_t r = FloatToBits(clip.right[pos + i]);
            bitsL[i] = l;
            bitsR[i] = r;
            if (l != r) blockMono = false;
        }

        uint8_t bestStereoMode = kStereoMono;
        bool haveCompressed = false;
        const auto aL = AnalyzeChannel(bitsL);
        if (blockMono) {
            bestPayload.clear();
            BitWriter bw(bestPayload);
            if (EncodeSingleChannelPayload(bw, bitsL, aL)) {
                bw.Flush();
                bestStereoMode = kStereoMono;
                haveCompressed = !bestPayload.empty();
            }
        } else {
            const auto aR = AnalyzeChannel(bitsR);
            bestPayload.clear();
            BitWriter bw(bestPayload);
            if (EncodeSingleChannelPayload(bw, bitsL, aL) &&
                EncodeSingleChannelPayload(bw, bitsR, aR)) {
                bw.Flush();
                bestStereoMode = kStereoIndependent;
                haveCompressed = !bestPayload.empty();
            }
            if (TryEncodeCoupledPayload(bitsL, bitsR, aL, aR, true, &trialPayload) &&
                (!haveCompressed || trialPayload.size() < bestPayload.size())) {
                bestPayload.swap(trialPayload);
                bestStereoMode = kStereoMidSide;
                haveCompressed = true;
            }
            if (TryEncodeCoupledPayload(bitsL, bitsR, aL, aR, false, &trialPayload) &&
                (!haveCompressed || trialPayload.size() < bestPayload.size())) {
                bestPayload.swap(trialPayload);
                bestStereoMode = kStereoLeftSide;
                haveCompressed = true;
            }
        }

        const size_t rawChBytes = n * sizeof(uint32_t);
        const size_t rawTotalBytes = 1 + (clipMono ? rawChBytes : rawChBytes * 2);
        const size_t compTotalBytes = haveCompressed ? (6 + bestPayload.size()) : SIZE_MAX;

        if (haveCompressed && compTotalBytes < rawTotalBytes) {
            if (compTotalBytes > maxOutputBytes || out->size() > maxOutputBytes - compTotalBytes) {
                return false;
            }
            out->push_back(kBlockCompressed);
            out->push_back(bestStereoMode);
            PutU32LE(*out, static_cast<uint32_t>(bestPayload.size()));
            out->insert(out->end(), bestPayload.begin(), bestPayload.end());
        } else {
            if (rawTotalBytes > maxOutputBytes || out->size() > maxOutputBytes - rawTotalBytes) {
                return false;
            }
            out->push_back(kBlockRaw);
            const size_t base = out->size();
            out->resize(base + rawChBytes * (clipMono ? 1 : 2));
            std::memcpy(out->data() + base, bitsL.data(), rawChBytes);
            if (!clipMono) {
                std::memcpy(out->data() + base + rawChBytes, bitsR.data(), rawChBytes);
            }
        }
        pos += n;
    }
    return out->size() <= maxOutputBytes;
}

bool DecodeAudioClip(std::span<const uint8_t> encoded, size_t expectedFrames,
                     std::vector<float> *left, std::vector<float> *right) {
    if (left == nullptr || right == nullptr) return false;
    return DecodeClipInternal<true>(encoded, expectedFrames, left, right);
}

bool ValidateEncodedAudioClip(std::span<const uint8_t> encoded, size_t expectedFrames) {
    return DecodeClipInternal<false>(encoded, expectedFrames, nullptr, nullptr);
}

}  // namespace bridge
