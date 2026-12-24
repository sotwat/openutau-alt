#pragma once

/*
 * The hash-keyed audio the mixer draws from. Everything OpenUtau sends is at 44.1 kHz
 * (PROTOCOL.md §6.1); the host asks for its own rate, so a clip is converted once on arrival
 * rather than per block.
 *
 * Worker thread only. The audio thread never touches the store, only the AudioClipPtrs a
 * snapshot handed it, which is why a clip is immutable once built.
 */

#include "messages.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace bridge {

/// One part's rendered audio at the host's sample rate, deinterleaved because that is how both
/// the resampler and every plugin format want it.
struct AudioClip {
    std::vector<float> left;
    std::vector<float> right;

    size_t Frames() const { return left.size(); }
    size_t Bytes() const { return (left.size() + right.size()) * sizeof(float); }
};

using AudioClipPtr = std::shared_ptr<const AudioClip>;

class AudioStore {
public:
    /// The rate everything on the wire is at (§6.1). Not negotiable: OpenUtau's render pipeline
    /// is fixed at it.
    static constexpr double kWireRate = 44100.0;

    /// Clips are converted on arrival, so a rate change invalidates all of them. They are
    /// dropped here; re-pulling them is the session's job, and the hashes are still in the last
    /// layout, so `getAudio` alone is enough — no message exists, or is needed, to ask OpenUtau
    /// to re-send a layout.
    void SetHostSampleRate(double rate);

    /// 0 until the host has reported one, which is when Insert starts working.
    double HostSampleRate() const { return hostRate_; }

    bool Holds(const std::string &hash) const;

    /// The hashes in `parts` that are not held, de-duplicated and in first-seen order: exactly
    /// what an `updatePartLayout` answer owes (§6.2).
    std::vector<std::string> Missing(const std::vector<PartLayout> &parts) const;

    /// Decodes wire bytes — 44.1 kHz stereo interleaved little-endian float32 — and converts
    /// them to the host rate. False if the payload is not whole stereo frames, or if no host
    /// rate is known yet.
    bool Insert(const std::string &hash, const std::vector<uint8_t> &pcm);
    /// Restores a snapshot whose PCM was already rendered at sourceRate. It is converted to the
    /// current host rate, rather than being interpreted as the fixed 44.1 kHz wire format.
    bool InsertAtSourceRate(const std::string &hash, std::span<const uint8_t> pcm,
                            double sourceRate);

    /// Restores a clip whose channels are already deinterleaved at sourceRate (avoids an
    /// intermediate interleaved copy when restoring compressed persisted state).
    bool InsertDeinterleaved(const std::string &hash, std::vector<float> left,
                             std::vector<float> right, double sourceRate);

    /// Null when not held. The pointer keeps the clip alive even if the store drops it, which is
    /// what lets a snapshot outlive a layout change.
    AudioClipPtr Find(const std::string &hash) const;

    /// Drops every clip not listed, so parts the user deleted stop costing memory.
    void Retain(const std::vector<std::string> &hashes);

    void Clear();

    size_t Count() const { return clips_.size(); }
    size_t Bytes() const;

private:
    double hostRate_ = 0.0;
    std::unordered_map<std::string, AudioClipPtr> clips_;
};

/// Encodes a stereo float32 AudioClip losslessly (bit-exact IEEE-754 preservation) into `out`.
/// Clears `out` first and writes the encoded clip. Returns false if the encoded output would
/// exceed `maxOutputBytes` or if `clip.left.size() != clip.right.size()`.
bool EncodeAudioClip(const AudioClip &clip, std::vector<uint8_t> *out,
                     size_t maxOutputBytes = SIZE_MAX);

/// Decodes a compressed clip payload produced by EncodeAudioClip into `left` and `right`
/// with exact frame count `expectedFrames`. Rejects any malformed, truncated, or trailing-byte
/// payload without partial success.
bool DecodeAudioClip(std::span<const uint8_t> encoded, size_t expectedFrames,
                     std::vector<float> *left, std::vector<float> *right);

/// Streaming validation of a compressed clip payload using O(1) scratch memory (no full-clip
/// float buffer allocation). Verifies every block, sample bound, and exact frame count.
bool ValidateEncodedAudioClip(std::span<const uint8_t> encoded, size_t expectedFrames);

}  // namespace bridge
