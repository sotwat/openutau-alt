#include "audio_store.h"

#include <doctest.h>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using bridge::AudioClip;
using bridge::AudioClipPtr;
using bridge::AudioStore;
using bridge::DecodeAudioClip;
using bridge::EncodeAudioClip;
using bridge::PartLayout;
using bridge::ValidateEncodedAudioClip;

namespace {

/// Interleaved little-endian float32, the way §6.1 puts it on the wire.
std::vector<uint8_t> Wire(const std::vector<float> &left, const std::vector<float> &right) {
    REQUIRE(left.size() == right.size());
    std::vector<uint8_t> bytes(left.size() * 2 * sizeof(float));
    for (size_t i = 0; i < left.size(); i++) {
        float pair[2] = {left[i], right[i]};
        std::memcpy(bytes.data() + i * 2 * sizeof(float), pair, sizeof(pair));
    }
    return bytes;
}

std::vector<float> Sine(size_t frames, double frequency, double rate, float amplitude = 1.0f) {
    std::vector<float> samples(frames);
    for (size_t i = 0; i < frames; i++) {
        samples[i] = static_cast<float>(
            amplitude * std::sin(2.0 * 3.14159265358979323846 * frequency *
                                 static_cast<double>(i) / rate));
    }
    return samples;
}

/// Over the middle of the signal only: a resampler's filter needs a few hundred samples at each
/// end to settle, and that ringing is not what these tests are about.
double MiddleRms(const std::vector<float> &samples) {
    if (samples.size() < 10) {
        return 0.0;
    }
    size_t from = samples.size() / 10;
    size_t to = samples.size() - samples.size() / 10;
    double sum = 0.0;
    for (size_t i = from; i < to; i++) {
        sum += static_cast<double>(samples[i]) * samples[i];
    }
    return std::sqrt(sum / static_cast<double>(to - from));
}

PartLayout Part(const std::string &hash) {
    PartLayout part;
    part.audioHash = hash;
    return part;
}

}  // namespace

TEST_CASE("Nothing is stored before the host reports its rate") {
    AudioStore store;
    CHECK(store.HostSampleRate() == 0.0);
    CHECK(!store.Insert("1", Wire({0.5f}, {-0.5f})));
    CHECK(store.Count() == 0);
}

TEST_CASE("At the wire rate a clip is stored sample for sample") {
    // 44.1 kHz is the common case and the one OpenUtau renders at; converting there would only
    // colour audio that needs no conversion at all.
    AudioStore store;
    store.SetHostSampleRate(44100.0);
    std::vector<float> left = {0.0f, 0.25f, -0.5f, 1.0f, -1.0f};
    std::vector<float> right = {1.0f, -0.25f, 0.5f, -1.0f, 0.0f};
    REQUIRE(store.Insert("1", Wire(left, right)));

    AudioClipPtr clip = store.Find("1");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 5);
    CHECK(clip->left == left);
    CHECK(clip->right == right);  // Channels split, not swapped or summed.
}

TEST_CASE("A ragged payload is refused") {
    AudioStore store;
    store.SetHostSampleRate(44100.0);
    std::vector<uint8_t> ragged(6, 0);
    CHECK(!store.Insert("1", ragged));
    CHECK(store.Count() == 0);
}

TEST_CASE("An empty part is a valid clip of no frames") {
    AudioStore store;
    store.SetHostSampleRate(48000.0);
    REQUIRE(store.Insert("1", {}));
    AudioClipPtr clip = store.Find("1");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 0);
}

TEST_CASE("A clip is converted to the host rate, keeping its length and level") {
    AudioStore store;
    store.SetHostSampleRate(48000.0);
    std::vector<float> tone = Sine(4410, 1000.0, 44100.0);
    REQUIRE(store.Insert("1", Wire(tone, tone)));

    AudioClipPtr clip = store.Find("1");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 4800);  // ceil(4410 * 48000 / 44100)
    CHECK(clip->left.size() == clip->right.size());
    // A full-scale sine is 0.7071 RMS; a resampler that dropped, doubled or attenuated frames
    // would not land there.
    CHECK(MiddleRms(clip->left) == doctest::Approx(0.7071).epsilon(0.02));
    CHECK(MiddleRms(clip->right) == doctest::Approx(0.7071).epsilon(0.02));
}

TEST_CASE("A persisted clip records its source rate instead of assuming 44.1 kHz") {
    AudioStore store;
    store.SetHostSampleRate(48000.0);
    std::vector<float> left = {0.0f, 0.25f, -0.5f, 1.0f};
    std::vector<float> right = {1.0f, -0.25f, 0.5f, -1.0f};
    REQUIRE(store.InsertAtSourceRate("saved", Wire(left, right), 48000.0));
    auto clip = store.Find("saved");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->left == left);
    CHECK(clip->right == right);

    store.SetHostSampleRate(44100.0);
    REQUIRE(store.InsertAtSourceRate("saved-again", Wire(left, right), 48000.0));
    clip = store.Find("saved-again");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 4 * 44100 / 48000 + 1); // ceil(4 * 44100 / 48000)
}

TEST_CASE("Conversion downwards works the same way") {
    AudioStore store;
    store.SetHostSampleRate(32000.0);
    std::vector<float> tone = Sine(8820, 440.0, 44100.0, 0.5f);
    REQUIRE(store.Insert("1", Wire(tone, tone)));

    AudioClipPtr clip = store.Find("1");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 6400);  // ceil(8820 * 32000 / 44100)
    CHECK(MiddleRms(clip->left) == doctest::Approx(0.3536).epsilon(0.02));
}

TEST_CASE("Silence stays silent through conversion") {
    AudioStore store;
    store.SetHostSampleRate(96000.0);
    std::vector<float> silence(1000, 0.0f);
    REQUIRE(store.Insert("1", Wire(silence, silence)));

    AudioClipPtr clip = store.Find("1");
    REQUIRE(static_cast<bool>(clip));
    for (float sample : clip->left) {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE("Missing names exactly what has to be pulled") {
    AudioStore store;
    store.SetHostSampleRate(44100.0);
    REQUIRE(store.Insert("held", Wire({0.0f}, {0.0f})));

    std::vector<PartLayout> parts = {Part("held"), Part("a"), Part("b"), Part("a"), Part("")};
    std::vector<std::string> missing = store.Missing(parts);
    // Held hashes, repeats and empty hashes all drop out; order follows the layout.
    REQUIRE(missing.size() == 2);
    CHECK(missing[0] == "a");
    CHECK(missing[1] == "b");
    CHECK(store.Missing({}).empty());
}

TEST_CASE("A host rate change drops the clips, since every one of them is at the old rate") {
    AudioStore store;
    store.SetHostSampleRate(44100.0);
    REQUIRE(store.Insert("1", Wire({0.5f}, {0.5f})));
    CHECK(store.Count() == 1);

    store.SetHostSampleRate(48000.0);
    CHECK(store.Count() == 0);
    CHECK(store.HostSampleRate() == 48000.0);
    // The same rate again is not a change, so it costs nothing.
    REQUIRE(store.Insert("1", Wire({0.5f}, {0.5f})));
    store.SetHostSampleRate(48000.0);
    CHECK(store.Count() == 1);
    // A host that reports nonsense is ignored rather than obeyed.
    store.SetHostSampleRate(0.0);
    CHECK(store.HostSampleRate() == 48000.0);
    CHECK(store.Count() == 1);
}

TEST_CASE("Retain frees what the layout no longer names") {
    AudioStore store;
    store.SetHostSampleRate(44100.0);
    REQUIRE(store.Insert("keep", Wire({0.5f}, {0.5f})));
    REQUIRE(store.Insert("drop", Wire({0.5f}, {0.5f})));
    CHECK(store.Bytes() == 4 * sizeof(float));

    // A clip handed out stays alive for as long as its holder needs it, which is what lets an
    // audio-thread snapshot outlive the layout that named it.
    AudioClipPtr borrowed = store.Find("drop");
    store.Retain({"keep"});
    CHECK(store.Count() == 1);
    CHECK(store.Holds("keep"));
    CHECK(!store.Holds("drop"));
    CHECK(!store.Find("drop"));
    REQUIRE(static_cast<bool>(borrowed));
    CHECK(borrowed->Frames() == 1);

    store.Clear();
    CHECK(store.Count() == 0);
    CHECK(store.Bytes() == 0);
}

namespace {

bool ClipsBitEqual(const AudioClip &a, const std::vector<float> &l, const std::vector<float> &r) {
    if (a.left.size() != l.size() || a.right.size() != r.size()) return false;
    return (l.empty() || std::memcmp(a.left.data(), l.data(), l.size() * sizeof(float)) == 0) &&
           (r.empty() || std::memcmp(a.right.data(), r.data(), r.size() * sizeof(float)) == 0);
}

std::vector<float> VocalHarmonic(size_t frames, double rate, bool quantize16, double phaseOffset = 0.0) {
    std::vector<float> out(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / rate;
        const double vib = 220.0 + 4.5 * std::sin(2.0 * 3.14159265358979323846 * 5.2 * t);
        const double env = 0.55 * (0.6 + 0.4 * std::sin(2.0 * 3.14159265358979323846 * 1.1 * t));
        double s = 0.0;
        for (int h = 1; h <= 6; ++h) {
            s += (1.0 / (h * h)) *
                 std::sin(2.0 * 3.14159265358979323846 * vib * h * t + phaseOffset * h);
        }
        float v = static_cast<float>(env * s);
        if (quantize16) {
            const int32_t q = static_cast<int32_t>(std::lrint(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
            v = static_cast<float>(q) / 32768.0f;
        }
        out[i] = v;
    }
    return out;
}

uint32_t XorShift32(uint32_t &state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

void PutU32(std::vector<uint8_t> &buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void WriteBitsVec(std::vector<uint8_t> &out, const std::vector<std::pair<uint32_t, int>> &items) {
    uint64_t acc = 0;
    int bits = 0;
    for (const auto &[val, count] : items) {
        for (int i = count - 1; i >= 0; --i) {
            acc = (acc << 1) | ((val >> i) & 1u);
            if (++bits == 8) {
                out.push_back(static_cast<uint8_t>(acc & 0xFFu));
                acc = 0;
                bits = 0;
            }
        }
    }
    if (bits > 0) {
        out.push_back(static_cast<uint8_t>((acc << (8 - bits)) & 0xFFu));
    }
}

void CheckRoundTrip(const AudioClip &clip, std::vector<uint8_t> *encodedOut = nullptr) {
    std::vector<uint8_t> encoded;
    REQUIRE(EncodeAudioClip(clip, &encoded));
    REQUIRE(ValidateEncodedAudioClip(encoded, clip.Frames()));
    std::vector<float> decL;
    std::vector<float> decR;
    REQUIRE(DecodeAudioClip(encoded, clip.Frames(), &decL, &decR));
    CHECK(ClipsBitEqual(clip, decL, decR));
    if (encodedOut != nullptr) {
        *encodedOut = std::move(encoded);
    }
}

}  // namespace

TEST_CASE("AudioStore::InsertDeinterleaved validates arguments and preserves samples") {
    AudioStore store;
    CHECK_FALSE(store.InsertDeinterleaved("no-rate", {0.25f}, {-0.25f}, 44100.0));
    store.SetHostSampleRate(44100.0);
    CHECK_FALSE(store.InsertDeinterleaved("mismatch", {0.25f, 0.5f}, {-0.25f}, 44100.0));
    CHECK_FALSE(store.InsertDeinterleaved("zero-src", {0.25f}, {-0.25f}, 0.0));
    CHECK_FALSE(store.InsertDeinterleaved("neg-src", {0.25f}, {-0.25f}, -44100.0));
    CHECK_FALSE(store.InsertDeinterleaved("nan-src", {0.25f}, {-0.25f},
                                          std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(store.InsertDeinterleaved("inf-src", {0.25f}, {-0.25f},
                                          std::numeric_limits<double>::infinity()));

    const std::vector<float> left = {0.0f, -0.0f, 0.25f, -0.75f};
    const std::vector<float> right = {1.0f, -1.0f, 0.5f, -0.5f};
    REQUIRE(store.InsertDeinterleaved("exact", left, right, 44100.0));
    AudioClipPtr clip = store.Find("exact");
    REQUIRE(static_cast<bool>(clip));
    CHECK(ClipsBitEqual(*clip, left, right));

    store.SetHostSampleRate(48000.0);
    std::vector<float> tone = Sine(4410, 1000.0, 44100.0);
    REQUIRE(store.InsertDeinterleaved("resampled", tone, tone, 44100.0));
    clip = store.Find("resampled");
    REQUIRE(static_cast<bool>(clip));
    CHECK(clip->Frames() == 4800);
    CHECK(MiddleRms(clip->left) == doctest::Approx(0.7071).epsilon(0.02));
}

TEST_CASE("Lossless codec preserves empty, tiny, block-boundary, and silence-run clips") {
    const std::vector<size_t> sizes = {0, 1, 2, 3, 4, 5, 11, 12, 13, 15, 16,
                                       2047, 2048, 2049, 4096, 4097};
    for (size_t n : sizes) {
        AudioClip clip;
        clip.left = VocalHarmonic(n, 44100.0, false);
        clip.right = clip.left;
        CheckRoundTrip(clip);
    }

    AudioClip pureSilence;
    pureSilence.left.assign(100000, 0.0f);
    pureSilence.right.assign(100000, 0.0f);
    std::vector<uint8_t> enc;
    CheckRoundTrip(pureSilence, &enc);
    CHECK(enc.size() == 2);

    AudioClip mixedSilence;
    auto phrase = VocalHarmonic(3000, 44100.0, true);
    mixedSilence.left.insert(mixedSilence.left.end(), 1000, 0.0f);
    mixedSilence.left.insert(mixedSilence.left.end(), phrase.begin(), phrase.end());
    mixedSilence.left.insert(mixedSilence.left.end(), 2500, 0.0f);
    mixedSilence.left.insert(mixedSilence.left.end(), phrase.begin(), phrase.end());
    mixedSilence.left.insert(mixedSilence.left.end(), 500, 0.0f);
    mixedSilence.right = mixedSilence.left;
    CheckRoundTrip(mixedSilence, &enc);
    CHECK(enc.size() < mixedSilence.Bytes() / 10);
}

TEST_CASE("Lossless codec achieves strong compression on 16-bit-originated and full float32 vocal audio") {
    // 16-bit-originated mono-identical stereo vocal (2s @ 44.1 kHz).
    AudioClip q16;
    q16.left = VocalHarmonic(88200, 44100.0, true);
    q16.right = q16.left;
    std::vector<uint8_t> encQ16;
    CheckRoundTrip(q16, &encQ16);
    CHECK(encQ16.size() * 5 < q16.Bytes());  // > 5x compression (< 20%)

    // Full float32 mono-identical stereo vocal created by resampling 44.1 kHz -> 48 kHz
    // so every mantissa bit is populated.
    AudioStore store;
    store.SetHostSampleRate(48000.0);
    auto base44 = VocalHarmonic(88200, 44100.0, true);
    REQUIRE(store.Insert("vocal48", Wire(base44, base44)));
    AudioClipPtr resampled = store.Find("vocal48");
    REQUIRE(static_cast<bool>(resampled));
    std::vector<uint8_t> encF32;
    CheckRoundTrip(*resampled, &encF32);
    CHECK(encF32.size() * 5 < resampled->Bytes() * 2);  // > 2.5x compression (< 40%)
}

TEST_CASE("Lossless codec handles correlated stereo, independent stereo, and mixed blocks") {
    const size_t frames = 16384;
    auto base = VocalHarmonic(frames, 44100.0, false);

    // Correlated stereo (panned vocal with slight difference).
    AudioClip correlated;
    correlated.left.resize(frames);
    correlated.right.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
        correlated.left[i] = base[i] * 0.9f;
        correlated.right[i] = base[i] * 0.7f;
    }
    std::vector<uint8_t> encCorr;
    CheckRoundTrip(correlated, &encCorr);
    CHECK(encCorr.size() * 5 < correlated.Bytes() * 3);  // < 60% of raw

    // Independent stereo with very different amplitudes / exponents.
    AudioClip indep;
    indep.left = VocalHarmonic(frames, 44100.0, false, 0.0);
    indep.right = VocalHarmonic(frames, 44100.0, false, 1.23);
    for (float &s : indep.right) {
        s *= 1e-5f;
    }
    CheckRoundTrip(indep);

    // Mixed clip: mono-identical block, true-stereo block, mono-identical block.
    AudioClip mixed;
    mixed.left.resize(6144);
    mixed.right.resize(6144);
    auto seg = VocalHarmonic(2048, 44100.0, false);
    for (size_t i = 0; i < 2048; ++i) {
        mixed.left[i] = seg[i];
        mixed.right[i] = seg[i];
        mixed.left[2048 + i] = seg[i];
        mixed.right[2048 + i] = -seg[i] * 0.5f;
        mixed.left[4096 + i] = seg[i];
        mixed.right[4096 + i] = seg[i];
    }
    CheckRoundTrip(mixed);
}

TEST_CASE("Lossless codec preserves special IEEE-754 bit patterns and falls back on noise") {
    AudioClip specials;
    const std::vector<uint32_t> specialBits = {
        0x00000000u,  // +0.0f
        0x80000000u,  // -0.0f
        std::bit_cast<uint32_t>(FLT_TRUE_MIN),
        std::bit_cast<uint32_t>(-FLT_TRUE_MIN),
        std::bit_cast<uint32_t>(1e-40f),
        std::bit_cast<uint32_t>(1e-37f),
        std::bit_cast<uint32_t>(-1e-37f),
        std::bit_cast<uint32_t>(1e37f),
        std::bit_cast<uint32_t>(-1e37f),
        std::bit_cast<uint32_t>(4.5f),
        std::bit_cast<uint32_t>(-4.5f),
        0x7F800000u,  // +Inf
        0xFF800000u,  // -Inf
        0x7FC01234u,  // quiet NaN with payload 1
        0xFFC05678u,  // quiet NaN with payload 2
    };
    // Embed specials inside a block of normal audio, inside silence-adjacent positions, and solo.
    specials.left.assign(4096, 0.0f);
    specials.right.assign(4096, 0.0f);
    auto tone = VocalHarmonic(1024, 44100.0, false);
    for (size_t i = 0; i < tone.size(); ++i) {
        specials.left[i] = tone[i];
        specials.right[i] = tone[i] * 0.8f;
    }
    for (size_t i = 0; i < specialBits.size(); ++i) {
        specials.left[i * 17] = std::bit_cast<float>(specialBits[i]);
        specials.right[2048 + i] = std::bit_cast<float>(specialBits[i]);
    }
    // Also place a lone -0.0f inside a long +0.0f region.
    specials.left[3000] = std::bit_cast<float>(0x80000000u);
    specials.right[3000] = 0.0f;
    CheckRoundTrip(specials);

    // Pure -0.0f clip must NOT be treated as +0.0f silence.
    AudioClip negZero;
    negZero.left.assign(64, std::bit_cast<float>(0x80000000u));
    negZero.right.assign(64, std::bit_cast<float>(0x80000000u));
    CheckRoundTrip(negZero);

    // ExactInt-adjacent clip with one NaN payload in stereo.
    AudioClip exactWithNan;
    exactWithNan.left = VocalHarmonic(256, 44100.0, true);
    exactWithNan.right = exactWithNan.left;
    exactWithNan.left[100] = std::bit_cast<float>(0x7FC01234u);
    exactWithNan.right[101] = std::bit_cast<float>(0xFFC05678u);
    CheckRoundTrip(exactWithNan);

    // Incompressible pseudo-random bit patterns fall back cleanly to raw (< 1% overhead).
    AudioClip noise;
    noise.left.resize(8192);
    noise.right.resize(8192);
    uint32_t rng = 0x12345678u;
    for (size_t i = 0; i < noise.left.size(); ++i) {
        noise.left[i] = std::bit_cast<float>(XorShift32(rng));
        noise.right[i] = std::bit_cast<float>(XorShift32(rng));
    }
    std::vector<uint8_t> encNoise;
    CheckRoundTrip(noise, &encNoise);
    CHECK(encNoise.size() < noise.Bytes() + noise.Bytes() / 100);
}

TEST_CASE("Lossless codec enforces maxOutputBytes exactly") {
    AudioClip clip;
    clip.left = VocalHarmonic(4096, 44100.0, false);
    clip.right = clip.left;
    std::vector<uint8_t> encoded;
    REQUIRE(EncodeAudioClip(clip, &encoded));
    const size_t exact = encoded.size();
    REQUIRE(exact > 2);

    std::vector<uint8_t> retry;
    CHECK(EncodeAudioClip(clip, &retry, exact));
    CHECK(retry == encoded);
    CHECK_FALSE(EncodeAudioClip(clip, &retry, exact - 1));
    CHECK_FALSE(EncodeAudioClip(clip, &retry, 0));
    CHECK_FALSE(EncodeAudioClip(clip, &retry, 1));
}

TEST_CASE("Lossless codec rejects malformed, truncated, trailing, and bit-flipped payloads") {
    std::vector<float> outL;
    std::vector<float> outR;

    // Header checks.
    CHECK_FALSE(ValidateEncodedAudioClip({}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{1}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{0, 0x02}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{2, 0x02}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{1, 0x04}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{1, 0x03}, 0));
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{1, 0x02, 0x00}, 10));  // silence with trailing byte
    CHECK_FALSE(ValidateEncodedAudioClip(std::vector<uint8_t>{1, 0x00}, 0));         // non-silence with 0 frames

    // Silence run bounds.
    {
        std::vector<uint8_t> bad = {1, 0x01, 0};
        PutU32(bad, 0);  // runFrames == 0
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 10));
        CHECK_FALSE(DecodeAudioClip(bad, 10, &outL, &outR));
    }
    {
        std::vector<uint8_t> bad = {1, 0x01, 0};
        PutU32(bad, 11);  // runFrames > expectedFrames
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 10));
        CHECK_FALSE(DecodeAudioClip(bad, 10, &outL, &outR));
    }
    // Invalid block types.
    for (uint8_t bt : {uint8_t{3}, uint8_t{255}}) {
        std::vector<uint8_t> bad = {1, 0x01, bt, 0, 0, 0, 0};
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 10));
    }
    // Invalid stereoMode on mono-identical clip and out-of-range stereoMode.
    for (uint8_t sm : {uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4}}) {
        std::vector<uint8_t> bad = {1, 0x01, 2, sm};
        PutU32(bad, 1);
        bad.push_back(0);
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Compressed payloadBytes == 0 or exceeding remaining bytes.
    {
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, 0);
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
        bad = {1, 0x01, 2, 0};
        PutU32(bad, 99);
        bad.push_back(0);
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Invalid sampleMode == 3.
    {
        std::vector<uint8_t> payload;
        WriteBitsVec(payload, {{3, 2}});
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, static_cast<uint32_t>(payload.size()));
        bad.insert(bad.end(), payload.begin(), payload.end());
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Non-zero byte-alignment padding bits on constant-zero channel (mode=0, 2 bits + bad pad).
    {
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, 1);
        bad.push_back(0x01);  // mode=00, padding=000001
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Invalid ExactInt gridExp (raw=278 -> out of range).
    {
        std::vector<uint8_t> payload;
        WriteBitsVec(payload, {{1, 2}, {278, 9}});
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, static_cast<uint32_t>(payload.size()));
        bad.insert(bad.end(), payload.begin(), payload.end());
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Invalid FloatGrid maxExp (raw=254 -> out of range).
    {
        std::vector<uint8_t> payload;
        WriteBitsVec(payload, {{2, 2}, {254, 8}, {0, 1}});
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, static_cast<uint32_t>(payload.size()));
        bad.insert(bad.end(), payload.begin(), payload.end());
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 4));
    }
    // Invalid predType (6, 7), LPC order > n, coefBits == 0, warmupBits == 27, partitionOrder == 5,
    // escapeBits == 31, and unary Rice bomb.
    auto wrapExact = [](const std::vector<std::pair<uint32_t, int>> &extra) {
        std::vector<std::pair<uint32_t, int>> bits = {{1, 2}, {150, 9}};
        bits.insert(bits.end(), extra.begin(), extra.end());
        std::vector<uint8_t> payload;
        WriteBitsVec(payload, bits);
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, static_cast<uint32_t>(payload.size()));
        bad.insert(bad.end(), payload.begin(), payload.end());
        return bad;
    };
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{6, 3}}), 4));
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{7, 3}}), 4));
    // LPC order=8 (7) > n=4
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{5, 3}, {7, 4}, {10, 4}, {8, 4}}), 4));
    // LPC coefBits=0
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{5, 3}, {0, 4}, {10, 4}, {0, 4}}), 4));
    // warmupBits=27
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{1, 3}, {27, 5}}), 4));
    // partitionOrder=5
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{0, 3}, {5, 3}}), 4));
    // escapeBits=31
    CHECK_FALSE(ValidateEncodedAudioClip(wrapExact({{0, 3}, {0, 3}, {31, 5}, {31, 5}}), 4));
    // Unary Rice bomb: all-zero stream with k=0 for 64 samples (must fail cleanly, never hang).
    {
        std::vector<uint8_t> payload;
        WriteBitsVec(payload, {{1, 2}, {150, 9}, {0, 3}, {0, 3}, {0, 5}});
        payload.resize(payload.size() + 32, 0x00);
        std::vector<uint8_t> bad = {1, 0x01, 2, 0};
        PutU32(bad, static_cast<uint32_t>(payload.size()));
        bad.insert(bad.end(), payload.begin(), payload.end());
        CHECK_FALSE(ValidateEncodedAudioClip(bad, 64));
        CHECK_FALSE(DecodeAudioClip(bad, 64, &outL, &outR));
    }

    // Truncation at EVERY byte offset, trailing byte, expectedFrames mismatch, and bit-flip sweep.
    AudioClip multi;
    multi.left = VocalHarmonic(5000, 44100.0, false);
    multi.right = VocalHarmonic(5000, 44100.0, false, 0.7);
    std::vector<uint8_t> enc;
    REQUIRE(EncodeAudioClip(multi, &enc));

    CHECK_FALSE(ValidateEncodedAudioClip(enc, multi.Frames() - 1));
    CHECK_FALSE(ValidateEncodedAudioClip(enc, multi.Frames() + 1));
    for (size_t len = 0; len < enc.size(); ++len) {
        const auto trunc = std::span<const uint8_t>(enc).subspan(0, len);
        CHECK_FALSE(ValidateEncodedAudioClip(trunc, multi.Frames()));
        CHECK_FALSE(DecodeAudioClip(trunc, multi.Frames(), &outL, &outR));
    }
    auto withTrail = enc;
    withTrail.push_back(0x00);
    CHECK_FALSE(ValidateEncodedAudioClip(withTrail, multi.Frames()));
    CHECK_FALSE(DecodeAudioClip(withTrail, multi.Frames(), &outL, &outR));

    // Flip every single bit in a representative subset across header, blocks, and payloads.
    const size_t stride = std::max<size_t>(1, enc.size() / 200);
    for (size_t i = 0; i < enc.size(); i += stride) {
        for (int b = 0; b < 8; ++b) {
            auto flipped = enc;
            flipped[i] ^= static_cast<uint8_t>(1u << b);
            const bool valid = ValidateEncodedAudioClip(flipped, multi.Frames());
            if (valid) {
                std::vector<float> dl, dr;
                if (DecodeAudioClip(flipped, multi.Frames(), &dl, &dr)) {
                    CHECK_FALSE(ClipsBitEqual(multi, dl, dr));
                }
            }
        }
    }
}
