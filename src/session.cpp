#include "session.h"

#include "clock.h"
#include "hash.h"
#include "log.h"
#include "messages.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>
#include <limits>
#include <unordered_set>

namespace bridge {
namespace {
constexpr char kPersistTag[] = {'O', 'U', 'S', '2'};
constexpr uint32_t kPersistVersionV1 = 1;
constexpr uint32_t kPersistVersionV2 = 2;
constexpr size_t kPersistHeaderBytes = sizeof(kPersistTag) + sizeof(uint32_t) + sizeof(int32_t) +
                                       sizeof(double) + sizeof(uint32_t);
constexpr size_t kPersistTrailerBytes = sizeof(uint64_t);  // Xxh64 checksum in v2
constexpr size_t kMaxSavedParts = 4096;
constexpr size_t kMaxHashBytes = 4096;
constexpr size_t kFrameBytes = 2 * sizeof(float);
constexpr size_t kMaxRestoredFrames = kMaxRestoredAudioBytes / kFrameBytes;

void PutBytes(std::vector<uint8_t> &out, const void *source, size_t bytes) {
    const auto *first = static_cast<const uint8_t *>(source);
    out.insert(out.end(), first, first + bytes);
}

template <class T> void Put(std::vector<uint8_t> &out, T value) {
    PutBytes(out, &value, sizeof(value));
}

template <class T> bool Read(const std::vector<uint8_t> &in, size_t &at, size_t end, T &value) {
    if (at > end || sizeof(value) > end - at) return false;
    std::memcpy(&value, in.data() + at, sizeof(value));
    at += sizeof(value);
    return true;
}

struct SavedPart {
    PartLayout layout;
    uint32_t frames = 0;
    size_t payloadOffset = 0;
    size_t payloadBytes = 0;
};

struct SavedProject {
    uint32_t version = 0;
    int32_t track = 0;
    double rate = 0.0;
    std::vector<SavedPart> parts;
};

bool ReadProject(const std::vector<uint8_t> &in, SavedProject &project,
                 size_t maxPersistBytes, bool validatePayloads) {
    if (in.size() < sizeof(kPersistTag) + sizeof(uint32_t) || in.size() > maxPersistBytes ||
        std::memcmp(in.data(), kPersistTag, sizeof(kPersistTag)) != 0) {
        return false;
    }
    size_t at = sizeof(kPersistTag);
    uint32_t version = 0;
    uint32_t count = 0;
    if (!Read(in, at, in.size(), version) ||
        (version != kPersistVersionV1 && version != kPersistVersionV2)) {
        return false;
    }
    size_t contentEnd = in.size();
    if (version == kPersistVersionV2) {
        if (in.size() < kPersistHeaderBytes + kPersistTrailerBytes) return false;
        contentEnd = in.size() - kPersistTrailerBytes;
        uint64_t storedHash = 0;
        std::memcpy(&storedHash, in.data() + contentEnd, sizeof(storedHash));
        if (Xxh64(in.data(), contentEnd) != storedHash) return false;
    }
    if (!Read(in, at, contentEnd, project.track) ||
        project.track < 0 || project.track > kMaxTrackNo ||
        !Read(in, at, contentEnd, project.rate) || !std::isfinite(project.rate) ||
        !Read(in, at, contentEnd, count) || count > kMaxSavedParts) {
        return false;
    }
    if (project.rate != 0 && (project.rate < 1000 || project.rate > 768000)) return false;
    project.version = version;
    project.parts.clear();
    project.parts.reserve(count);
    size_t totalFrames = 0;
    for (uint32_t i = 0; i < count; ++i) {
        SavedPart part{};
        auto &layout = part.layout;
        uint32_t hashSize = 0;
        uint32_t frames = 0;
        if (!Read(in, at, contentEnd, layout.trackNo) || layout.trackNo < 0 ||
            !Read(in, at, contentEnd, layout.startMs) || !std::isfinite(layout.startMs) ||
            !Read(in, at, contentEnd, layout.endMs) || !std::isfinite(layout.endMs) ||
            !Read(in, at, contentEnd, hashSize) || hashSize > kMaxHashBytes ||
            hashSize > contentEnd - at) {
            return false;
        }
        layout.audioHash.assign(reinterpret_cast<const char *>(in.data() + at), hashSize);
        at += hashSize;
        if (!Read(in, at, contentEnd, frames) || (frames && project.rate == 0)) return false;
        if (frames > kMaxRestoredFrames - totalFrames) return false;
        totalFrames += frames;
        part.frames = frames;
        if (version == kPersistVersionV1) {
            if (frames > (contentEnd - at) / kFrameBytes) return false;
            part.payloadOffset = at;
            part.payloadBytes = static_cast<size_t>(frames) * kFrameBytes;
            at += part.payloadBytes;
        } else if (frames > 0) {
            uint32_t payloadBytes = 0;
            if (!Read(in, at, contentEnd, payloadBytes) ||
                payloadBytes == 0 || payloadBytes > contentEnd - at) {
                return false;
            }
            part.payloadOffset = at;
            part.payloadBytes = payloadBytes;
            at += payloadBytes;
            if (validatePayloads) {
                const auto encoded =
                    std::span<const uint8_t>(in).subspan(part.payloadOffset, part.payloadBytes);
                if (!ValidateEncodedAudioClip(encoded, frames)) return false;
            }
        }
        project.parts.push_back(std::move(part));
    }
    return at == contentEnd;
}
}  // namespace

Session::~Session() {
    Stop();
}

bool Session::Start(std::function<void()> onStateChange) {
    if (running_.load()) {
        return true;
    }
#if defined(__APPLE__)
    // On macOS the relay is not a fallback for a host that denies listen(); it is the only
    // arrangement that works. Logic runs Audio Units inside AUHostingServiceXPC, whose
    // sandbox rewrites TMPDIR to a private `.../T/AUHostingService/` directory. A plugin
    // that listens directly therefore publishes its advertisement where OpenUtau - which
    // resolves the *user's* temp directory - can never see it. The relay runs as a login
    // agent outside that sandbox, so it advertises where OpenUtau looks and forwards to
    // the plugin. Listening directly here is not a faster path, it is an invisible one.
    //
    // A test is not inside that sandbox and has no relay to dial, so it listens directly.
    if (directListenerForTest_) {
        if (!listener_.Start()) {
            return false;
        }
    } else {
        relayMode_ = true;
    }
#else
    if (!listener_.Start()) {
        return false;
    }
#endif
    // Bound first, advertised second: OpenUtau reads an advertisement as a promise that the port
    // is already listening, and deletes any file whose port it can bind itself (§4). The display
    // name is left to the stem, since a host does not say which track a plugin is on until later.
    if (listener_.Port() != 0) {
        if (!discovery_.Publish(listener_.Port(), std::string())) {
            listener_.Stop();
#if defined(__APPLE__)
            relayMode_ = true;
#else
            return false;
#endif
        }
    }
    onStateChange_ = std::move(onStateChange);
    stop_.store(false);
    running_.store(true);
    worker_ = std::thread([this] { Run(); });
    BRIDGE_INFO("Bridge %s.", listener_.Port() ? "listening directly" : "using local relay");
    return true;
}

void Session::Stop() {
    if (!running_.load()) {
        return;
    }
    stop_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
    // After the worker is gone: an advertisement must never outlive the thread that would
    // answer on it.
    discovery_.Remove();
    listener_.Stop();
#if defined(__APPLE__)
    relayPending_.reset();
#endif
    recording_.store(0);
    sessionId_.clear();
    sessionNotes_.clear();
    connection_.reset();
    stream_.reset();
    connected_.store(false);
    running_.store(false);
}

void Session::Run() {
    while (!stop_.load()) {
        try {
            ApplyPersistedState();
        } catch (const std::bad_alloc &) {
            BRIDGE_WARN("Could not allocate memory while restoring the saved project.");
        }
        PumpInputs();
        ServeConnection();
        PumpPlayhead();
        PumpTempo();
        // Logging locks, so the audio thread only counts notes and this worker reports them.
        DrainNotes();
        if (dirty_) {
            dirty_ = false;
            Republish();
        }
        // Stored after the snapshot it describes, so a bounce that sees "synced" is looking at a
        // timeline that already holds every part rather than one about to be replaced.
        const bool audioComplete = store_.Missing(layout_).empty();
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            synced_.store(!pendingState_ && audioComplete && builtTrack_ == trackNo_.load());
            restoring_.store(pendingState_ != nullptr);
        }
        // Retired snapshots are freed here, on this thread: releasing one can take a lock inside
        // the allocator, and the audio thread is the one thread that must never wait for it.
        timeline_.Collect();
        try {
            UpdatePersistedState();
        } catch (const std::bad_alloc &) {
            std::lock_guard<std::mutex> lock(stateMutex_);
            persistedUnavailable_ = true;
            BRIDGE_WARN("Could not allocate memory while saving the project.");
        }
        if (externalEdit_) {
            externalEdit_ = false;
            if (onStateChange_) onStateChange_();
        }
    }
}

bool Session::GetPersistedState(std::shared_ptr<const std::vector<uint8_t>> &state,
                                bool waitForTransfer) const {
    std::unique_lock<std::mutex> lock(stateMutex_);
    if (waitForTransfer && !pendingState_ && running_.load() && persistedDirty_.load()) {
        stateReady_.wait_for(lock, std::chrono::milliseconds(500), [this] {
            return !persistedDirty_.load();
        });
    }
    if (waitForTransfer && persistedUnavailable_ && connected_.load()) {
        // Logic can query class info while OpenUtau is still delivering the new clips.
        stateReady_.wait_for(lock, std::chrono::seconds(2), [this] {
            return !persistedUnavailable_ || !connected_.load();
        });
    }
    if (persistedUnavailable_) return false;
    state = pendingState_ ? pendingState_ : persistedState_;
    // A host may override the route and save again before audio activation.
    // Keep the immutable clip data intact, including snapshots waiting for a sample rate.
    if (waitForTransfer && state && state->size() >= kPersistHeaderBytes) {
        const int32_t track = trackNo_.load();
        lock.unlock();
        constexpr size_t offset = sizeof(kPersistTag) + sizeof(uint32_t);
        if (std::memcmp(state->data() + offset, &track, sizeof(track)) != 0) {
            auto copy = std::make_shared<std::vector<uint8_t>>(*state);
            std::memcpy(copy->data() + offset, &track, sizeof(track));
            uint32_t version;
            std::memcpy(&version, copy->data() + sizeof(kPersistTag), sizeof(version));
            if (version == kPersistVersionV2) {
                const size_t end = copy->size() - kPersistTrailerBytes;
                const auto checksum = Xxh64(copy->data(), end);
                std::memcpy(copy->data() + end, &checksum, sizeof(checksum));
            }
            state = std::move(copy);
        }
    }
    return true;
}

bool Session::QueuePersistedState(std::vector<uint8_t> state) {
    SavedProject project;
    if (!ReadProject(state, project, persistLimit_.load(), /*validatePayloads=*/true)) {
        return false;
    }
    auto snapshot = std::make_shared<const std::vector<uint8_t>>(std::move(state));
    std::lock_guard<std::mutex> lock(stateMutex_);
    trackNo_.store(project.track);
    pendingStateTrackEpoch_ = trackEpoch_.fetch_add(1) + 1;
    pendingState_ = std::move(snapshot);
    restoring_.store(true);
    synced_.store(false);
    hopeless_.store(false);
    persistedUnavailable_ = false;
    stateReady_.notify_all();
    return true;
}

void Session::RestoreLegacyTrack(int track) {
    SetTrackNo(track);
    std::vector<uint8_t> empty;
    PutBytes(empty, kPersistTag, sizeof(kPersistTag));
    Put(empty, kPersistVersionV2);
    Put(empty, static_cast<int32_t>(track));
    Put(empty, 0.0);
    Put(empty, uint32_t{0});
    Put(empty, Xxh64(empty.data(), empty.size()));
    QueuePersistedState(std::move(empty));
}

void Session::UpdatePersistedState() {
    if (!persistedDirty_.exchange(false)) return;
    struct DirtyNotifier {
        std::condition_variable &cv;
        ~DirtyNotifier() { cv.notify_all(); }
    } notifier{stateReady_};
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (pendingState_) return;
        persistedUnavailable_ = true;
    }
    if (layout_.size() > kMaxSavedParts) return;
    const size_t limit = persistLimit_.load();
    if (kPersistHeaderBytes + kPersistTrailerBytes > limit) {
        BRIDGE_WARN("Audio exceeds the project state size limit.");
        return;
    }
    std::unordered_set<std::string> savedAudio;
    std::vector<AudioClipPtr> payloads;
    payloads.reserve(layout_.size());
    size_t uniqueFrames = 0;
    for (const auto &part : layout_) {
        if (part.audioHash.size() > kMaxHashBytes) return;
        AudioClipPtr clip;
        if (!part.audioHash.empty() && savedAudio.insert(part.audioHash).second) {
            clip = store_.Find(part.audioHash);
            if (!clip) return;  // OnAudio retries when the requested render arrives.
            if (clip->Frames() > std::numeric_limits<uint32_t>::max() ||
                clip->Frames() > kMaxRestoredFrames - uniqueFrames) {
                BRIDGE_WARN("Audio exceeds the project state size limit.");
                return;
            }
            uniqueFrames += clip->Frames();
        }
        payloads.push_back(std::move(clip));
    }

    const size_t contentLimit = limit - kPersistTrailerBytes;
    const double currentRate = store_.HostSampleRate();
    std::vector<uint8_t> out;
    PutBytes(out, kPersistTag, sizeof(kPersistTag));
    Put(out, kPersistVersionV2);
    Put(out, static_cast<int32_t>(trackNo_.load()));
    Put(out, currentRate);
    Put(out, static_cast<uint32_t>(layout_.size()));

    std::unordered_map<std::string, CachedClipSlice> newCache;
    std::vector<uint8_t> encoded;
    for (size_t i = 0; i < layout_.size(); ++i) {
        const auto &part = layout_[i];
        const auto &clip = payloads[i];
        const size_t partHeader = sizeof(part.trackNo) + sizeof(part.startMs) +
                                  sizeof(part.endMs) + 2 * sizeof(uint32_t) +
                                  part.audioHash.size();
        if (partHeader > contentLimit - out.size()) {
            BRIDGE_WARN("Audio exceeds the project state size limit.");
            return;
        }
        Put(out, part.trackNo);
        Put(out, part.startMs);
        Put(out, part.endMs);
        Put(out, static_cast<uint32_t>(part.audioHash.size()));
        PutBytes(out, part.audioHash.data(), part.audioHash.size());
        // A repeated hash needs only its layout. Restore resolves both parts from the store.
        const size_t frames = clip ? clip->Frames() : 0;
        Put(out, static_cast<uint32_t>(frames));
        if (clip && frames > 0) {
            if (sizeof(uint32_t) > contentLimit - out.size()) {
                BRIDGE_WARN("Audio exceeds the project state size limit.");
                return;
            }
            const size_t budget = contentLimit - out.size() - sizeof(uint32_t);
            size_t payloadOffset = 0;
            size_t payloadLength = 0;
            bool reused = false;
            if (persistedCacheSource_ && persistedCacheRate_ == currentRate) {
                const auto found = persistedCache_.find(part.audioHash);
                if (found != persistedCache_.end() &&
                    found->second.clip.lock() == clip &&
                    found->second.offset <= persistedCacheSource_->size() &&
                    found->second.length <= persistedCacheSource_->size() - found->second.offset) {
                    if (found->second.length > budget) {
                        BRIDGE_WARN("Audio exceeds the project state size limit.");
                        return;
                    }
                    const uint32_t len32 = static_cast<uint32_t>(found->second.length);
                    Put(out, len32);
                    payloadOffset = out.size();
                    payloadLength = found->second.length;
                    PutBytes(out, persistedCacheSource_->data() + found->second.offset,
                             found->second.length);
                    reused = true;
                }
            }
            if (!reused) {
                if (!EncodeAudioClip(*clip, &encoded, budget) || encoded.empty() ||
                    encoded.size() > budget ||
                    encoded.size() > std::numeric_limits<uint32_t>::max()) {
                    BRIDGE_WARN("Audio exceeds the project state size limit.");
                    return;
                }
                Put(out, static_cast<uint32_t>(encoded.size()));
                payloadOffset = out.size();
                payloadLength = encoded.size();
                PutBytes(out, encoded.data(), encoded.size());
            }
            newCache[part.audioHash] = CachedClipSlice{clip, payloadOffset, payloadLength};
        }
    }
    Put(out, Xxh64(out.data(), out.size()));
    if (out.size() > limit) {
        BRIDGE_WARN("Audio exceeds the project state size limit.");
        return;
    }
    auto snapshot = std::make_shared<const std::vector<uint8_t>>(std::move(out));
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        persistedState_ = snapshot;
        persistedUnavailable_ = false;
        stateReady_.notify_all();
    }
    persistedCacheSource_ = std::move(snapshot);
    persistedCacheRate_ = currentRate;
    persistedCache_ = std::move(newCache);
}

void Session::ApplyPersistedState() {
    if (store_.HostSampleRate() <= 0) return;
    std::shared_ptr<const std::vector<uint8_t>> snapshot;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        snapshot = pendingState_;
    }
    if (!snapshot) return;
    SavedProject project;
    if (!ReadProject(*snapshot, project, kPersistLimit, /*validatePayloads=*/false)) return;
    AudioStore restored;
    restored.SetHostSampleRate(store_.HostSampleRate());
    std::vector<PartLayout> parts;
    size_t trackSlots = static_cast<size_t>(project.track) + 1;
    size_t restoredFrames = 0;
    std::vector<float> left;
    std::vector<float> right;
    for (auto &part : project.parts) {
        if (part.frames > 0 && !restored.Holds(part.layout.audioHash)) {
            const double resampled = std::ceil(
                static_cast<double>(part.frames) * store_.HostSampleRate() / project.rate);
            if (!std::isfinite(resampled) ||
                resampled > static_cast<double>(kMaxRestoredFrames - restoredFrames)) {
                return;
            }
            restoredFrames += static_cast<size_t>(resampled);
            const auto payload =
                std::span<const uint8_t>(*snapshot).subspan(part.payloadOffset, part.payloadBytes);
            if (project.version == kPersistVersionV1) {
                if (!restored.InsertAtSourceRate(part.layout.audioHash, payload, project.rate)) {
                    return;
                }
            } else {
                if (!DecodeAudioClip(payload, part.frames, &left, &right)) return;
                if (!restored.InsertDeinterleaved(part.layout.audioHash, std::move(left),
                                                  std::move(right), project.rate)) {
                    return;
                }
                left.clear();
                right.clear();
            }
        }
        // Only the first 64 routes are selectable. Other parts need no placeholder track.
        if (part.layout.trackNo <= kMaxTrackNo)
            trackSlots = std::max(trackSlots, static_cast<size_t>(part.layout.trackNo) + 1);
        parts.push_back(std::move(part.layout));
    }
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (pendingState_ != snapshot) return;
    const bool keepRestoredTrack = (trackEpoch_.load() == pendingStateTrackEpoch_);
    const int activeTrack = keepRestoredTrack ? project.track : trackNo_.load();
    if (activeTrack >= 0 && activeTrack <= kMaxTrackNo) {
        trackSlots = std::max(trackSlots, static_cast<size_t>(activeTrack) + 1);
    }
    tracks_.resize(trackSlots);
    store_ = std::move(restored);
    if (keepRestoredTrack) {
        trackNo_.store(project.track);
    }
    layout_ = std::move(parts);
    dirty_ = true;
    persistedState_ = snapshot;
    pendingState_.reset();
    persistedCache_.clear();
    persistedCacheSource_.reset();
    persistedCacheRate_ = 0.0;
    if (project.version == kPersistVersionV1 || !keepRestoredTrack) {
        // Re-encode legacy uncompressed snapshots or an updated track choice on the next save pass.
        persistedDirty_.store(true);
    }
}

void Session::PumpInputs() {
    double rate = hostRate_.load();
    if (rate > 0.0 && rate != store_.HostSampleRate()) {
        BRIDGE_INFO("Host sample rate is %.0f Hz; every part is converted again at it.", rate);
        store_.SetHostSampleRate(rate);
        dirty_ = true;
        if (connection_ != nullptr) {
            // The layout still names the parts and §6.2 has no message for asking OpenUtau to
            // re-send one, so the hashes are the whole request.
            connection_->RequestAudio(store_.Missing(layout_));
        } else if (!layout_.empty()) {
            BRIDGE_WARN("Nothing is connected to re-pull %zu parts from; they are silent until "
                        "OpenUtau comes back.",
                        layout_.size());
        }
    }
    int track = trackNo_.load();
    if (track != builtTrack_) {
        builtTrack_ = track;
        dirty_ = true;
    }
    // A start nobody is connected to hear is not owed a notification, so the flag is consumed
    // either way rather than held for a connection that may never arrive.
    if (playbackStarted_.exchange(false) && connection_ != nullptr) {
        connection_->SendNotification(kind::kPlaybackStarted, BuildEmptyPayload());
    }
}

void Session::ServeConnection() {
    if (connection_ != nullptr) {
        if (connection_->Poll(kPollMs)) {
            return;
        }
        BRIDGE_INFO("Connection ended: %s", connection_->EndDetail().c_str());
        recording_.store(0);
        sessionId_.clear();
        sessionNotes_.clear();
        connection_.reset();
        stream_.reset();
        connected_.store(false);
        // The snapshot and the audio behind it are kept: a project whose editor has closed is
        // still a project the DAW can play and mix.
        return;
    }
    std::unique_ptr<SocketStream> accepted;
#if defined(__APPLE__)
    if (relayMode_) {
        if (!relayPending_ && NowMs() >= nextRelayAttemptMs_) {
            relayPending_ = ConnectLoopback(kRelayPort, false);
            nextRelayAttemptMs_ = NowMs() + 1000;
        }
        if (relayPending_) {
            char ready = 0;
            int read = relayPending_->Read(&ready, 1, kPollMs);
            if (read == 1 && ready == 'R') {
                accepted = std::move(relayPending_);
            } else if (read < 0 || (read == 1 && ready != 'R')) {
                relayPending_.reset();
            }
        }
    } else
#endif
    {
        accepted = listener_.Accept(kPollMs);
    }
    if (!accepted) {
        return;
    }
    BRIDGE_INFO("OpenUtau connected%s.", listener_.Port() ? " directly" : " through relay");
    stream_ = std::move(accepted);
    // Cast here rather than in make_unique: the handler base is private, so only a member of
    // this class may perform the conversion.
    connection_ = std::make_unique<Connection>(stream_.get(),
                                               static_cast<ConnectionHandler *>(this));
    connected_.store(true);
    // A fresh connection knows nothing of what was reported before it. Inverting the last-sent
    // play state makes the current one a change, so position and tempo are reported immediately
    // rather than after their first interval.
    sentPlaying_ = !playing_.load();
    sentPositionMs_ = 0.0;
    lastPlayheadMs_ = 0;
    tempoSent_ = false;
}

void Session::Republish() {
    // The store's rate rather than the host's: it is the rate the clips have actually been
    // converted to, so a snapshot can never claim one its audio is not at.
    timeline_.Publish(
        BuildTimeline(layout_, tracks_, store_, builtTrack_, store_.HostSampleRate()));
}

void Session::OnUstx(const std::string &ustx) {
    ustx_ = ustx;
    BRIDGE_INFO("Project baseline received, %zu bytes.", ustx.size());
}

std::vector<std::string> Session::OnPartLayout(const std::vector<PartLayout> &parts) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        persistedUnavailable_ = true;
    }
    layout_ = parts;
    std::vector<std::string> missing = store_.Missing(parts);
    std::vector<std::string> named;
    named.reserve(parts.size());
    for (const PartLayout &part : parts) {
        if (!part.audioHash.empty()) {
            named.push_back(part.audioHash);
        }
    }
    // A layout is the whole truth about the project, so what it does not name is a part that was
    // deleted or re-rendered — and part audio is by far the largest thing this plugin holds.
    store_.Retain(named);
    dirty_ = true;
    persistedDirty_.store(true);
    externalEdit_ = true;
    return missing;
}

void Session::OnTracks(const std::vector<TrackInfo> &tracks) {
    // Worker-owned copy for the timeline; a second copy under the UI mutex for the window.
    tracks_ = tracks;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        uiTracks_ = tracks;
    }
    dirty_ = true;
    persistedDirty_.store(true);
}

void Session::OnProjectInfo(const ProjectInfo &info) {
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        projectName_ = info.name;
        projectSaved_ = info.saved;
    }
    BRIDGE_INFO("Project is \"%s\" (%s).", info.name.c_str(),
                info.saved ? "saved" : "unsaved");
}

void Session::PumpPlayhead() {
    // A pending playbackStarted goes out first (PumpInputs sends it). Reporting a position
    // ahead of the start it belongs to would scramble the order at the receiver, so this
    // waits a round rather than racing the flag.
    if (playbackStarted_.load()) {
        return;
    }
    if (connection_ == nullptr || !hasPosition_.load()) {
        return;
    }
    bool playing = playing_.load();
    double positionMs = positionSeconds_.load() * 1000.0;
    int64_t now = NowMs();
    bool due = false;
    if (playing != sentPlaying_) {
        // A state change is never throttled: it is what tells OpenUtau the DAW has started,
        // stopped or begun scrubbing.
        due = true;
    } else if (playing) {
        due = now - lastPlayheadMs_ >= kPlayheadIntervalMs;
    } else {
        // Parked: only movement is news, so a scrub is reported and a still playhead is not.
        due = std::abs(positionMs - sentPositionMs_) > kPlayheadScrubMs;
    }
    if (!due) {
        return;
    }
    if (connection_->SendNotification(kind::kPlayhead,
                                      BuildPlayheadPayload(positionMs, playing))) {
        sentPlaying_ = playing;
        sentPositionMs_ = positionMs;
        lastPlayheadMs_ = now;
    }
}

void Session::PumpTempo() {
    if (connection_ == nullptr || !hasTempo_.load()) {
        return;
    }
    double tempo = tempo_.load();
    if (tempoSent_ && std::abs(tempo - sentTempo_) <= kTempoEpsilon) {
        return;
    }
    if (connection_->SendNotification(kind::kBpm, BuildBpmPayload(tempo))) {
        sentTempo_ = tempo;
        tempoSent_ = true;
    }
}

void Session::OnAudio(const std::string &hash, std::vector<uint8_t> &&pcm) {
    if (!store_.Insert(hash, pcm)) {
        BRIDGE_WARN("Audio for %s was not stored, so its part stays silent.", hash.c_str());
        return;
    }
    dirty_ = true;
    persistedDirty_.store(true);
    externalEdit_ = true;
}

void Session::Render(int64_t fromFrame, size_t frames, float *left, float *right) {
    if (frames == 0) {
        return;
    }
    // Assigning, not adding: this is the only source of the plugin's output, and a host is not
    // required to hand over a cleared buffer.
    std::memset(left, 0, frames * sizeof(float));
    std::memset(right, 0, frames * sizeof(float));
    if (offline_.load() && !synced_.load() && !hopeless_.load()) {
        // Only ever here on a bounce, where this thread has no deadline. In real time the check
        // above is two atomic loads and nothing more.
        WaitForSync();
    }
    // Scoped to the block on purpose. A borrow held any longer would stop the worker from ever
    // freeing the snapshot it replaced.
    TimelineBox::Borrow borrow(timeline_);
    if (!borrow) {
        return;
    }
    MixTimeline(*borrow.Get(), fromFrame, frames, left, right);
}

bool Session::WaitForSync() {
    int64_t deadline = NowMs() + kOfflineWaitMs;
    while (NowMs() < deadline) {
        if (synced_.load()) {
            return true;
        }
        if (!connected_.load() && !restoring_.load()) {
            // Nobody is going to send the rest of it. A project whose editor has been closed
            // still bounces the audio it has, which is the same promise playback makes.
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    BRIDGE_WARN("Waited %d ms for the rest of the project and it did not arrive; the bounce goes "
                "on with what is held.",
                kOfflineWaitMs);
    hopeless_.store(true);
    return false;
}

void Session::NoteTransport(bool hasPosition, double seconds, bool playing, bool hasTempo,
                            double tempo) {
    if (playing && hasPosition && std::isfinite(seconds)) lastPlayingMs_.store(seconds * 1000.0);
    hasPosition_.store(hasPosition);
    positionSeconds_.store(seconds);
    playing_.store(playing);
    hasTempo_.store(hasTempo);
    tempo_.store(tempo);
    if (playing && !wasPlaying_) {
        playbackStarted_.store(true);
    }
    wasPlaying_ = playing;
}

void Session::ObserveNote(int key, int velocity, bool on, double atMs) {
    // Nothing is captured unless a session is open. A host re-sends the same notes on every
    // playback, cycle repeat and locate, so recording continuously would accumulate
    // duplicates faster than a user could clear them (§6.3).
    const auto take = recording_.load(std::memory_order_acquire);
    if (!take || !std::isfinite(atMs)) {
        return;
    }
    if (key < 0 || key > 127) {
        return;
    }
    const uint64_t write = noteWrite_.load(std::memory_order_relaxed);
    if (write - noteRead_ >= kNoteRingSize) {
        // The worker is behind. Dropping the newest note is better than blocking process().
        notesDropped_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    CapturedNote &slot = noteRing_[write % kNoteRingSize];
    slot.take = take;
    slot.key = key;
    slot.velocity = velocity;
    slot.on = on;
    slot.atMs = atMs;
    // Release, so a worker that sees this index also sees the fields above it.
    noteWrite_.store(write + 1, std::memory_order_release);
}

int Session::DrainNotes() {
    const uint64_t write = noteWrite_.load(std::memory_order_acquire);
    if (write == noteRead_) {
        return 0;
    }
    int taken = 0;
    while (noteRead_ != write) {
        const CapturedNote slot = noteRing_[noteRead_ % kNoteRingSize];
        const int key = slot.key;
        const int velocity = slot.velocity;
        const bool on = slot.on;
        const double atMs = slot.atMs;
        ++noteRead_;
        ++taken;
        if (sessionId_.empty() || slot.take != sessionCounter_) {
            continue;
        }
        // Notes outside the window the session asked for are dropped here as well as on the
        // receiving side: a note the user did not record should not be trusted to a peer.
        if (atMs < sessionStartMs_ || atMs >= sessionEndMs_) {
            continue;
        }
        if (on) {
            // A retrigger of a pitch that is still held closes the previous note rather than
            // discarding it, so a fast repeat is not silently collapsed into one note.
            OpenNote &existing = openNotes_[key];
            if (existing.held) {
                AppendCapturedNote(existing.key, existing.startMs, atMs - existing.startMs,
                                   existing.velocity);
            }
            existing.key = key;
            existing.startMs = atMs;
            existing.velocity = velocity;
            existing.held = true;
        } else {
            OpenNote &existing = openNotes_[key];
            if (existing.held) {
                AppendCapturedNote(existing.key, existing.startMs, atMs - existing.startMs,
                                   existing.velocity);
                existing.held = false;
            }
        }
    }
    const uint64_t dropped = notesDropped_.exchange(0, std::memory_order_relaxed);
    if (dropped > 0) {
        BRIDGE_WARN("Dropped %llu note events: the worker did not drain the ring in time.",
                    static_cast<unsigned long long>(dropped));
    }
    return taken;
}

void Session::AppendCapturedNote(int key, double startMs, double durationMs, int velocity) {
    if (sessionNotes_.size() >= kMaxSessionNotes) {
        return;
    }
    DawNote note;
    note.tone = key;
    note.startMs = startMs;
    note.durationMs = durationMs < 0.0 ? 0.0 : durationMs;
    note.velocity = velocity;
    sessionNotes_.push_back(note);
}

std::string Session::OnRecordStart(const RecordStartRequest &request) {
    if (recording_.load()) {
        return std::string();
    }
    // A session opened mid-phrase would otherwise inherit note-ons from before it: a key held
    // down when the user pressed record has no note-off inside the window and would never be
    // closed. Starting from a clean slate makes every note in the window self-contained.
    for (auto &open : openNotes_) {
        open.held = false;
    }
    sessionNotes_.clear();
    sessionTrackNo_ = request.trackNo;
    sessionStartMs_ = request.startMs;
    sessionEndMs_ = request.endMs;
    sessionId_ = "r-" + std::to_string(++sessionCounter_);
    // Last: the audio thread starts capturing as soon as this is set.
    lastPlayingMs_.store(0.0);
    recording_.store(sessionCounter_, std::memory_order_release);
    BRIDGE_INFO("Recording session %s open: track %d, [%.1f, %.1f) ms.", sessionId_.c_str(),
                sessionTrackNo_, sessionStartMs_, sessionEndMs_);
    return sessionId_;
}

int Session::OnRecordStop(const RecordStopRequest &request) {
    // Only the matching session may close this one. A stale stop from a previous session must
    // not tear down a session that has since opened.
    if (!recording_.load() || request.sessionId != sessionId_) {
        return 0;
    }
    // Stop capturing first, then drain: whatever the audio thread captured before this point
    // is still in the ring and belongs to the session.
    recording_.store(0, std::memory_order_release);
    DrainNotes();

    int sent = 0;
    if (request.commit) {
        // Any note still held has no note-off in the window, so its duration is unknown. It is
        // capped at the last playhead position when the DAW stopped early.
        const double stoppedAt = lastPlayingMs_.load();
        for (auto &open : openNotes_) {
            if (open.held) {
                AppendCapturedNote(open.key, open.startMs,
                                   std::min(sessionEndMs_, stoppedAt > open.startMs ? stoppedAt : sessionEndMs_) - open.startMs, open.velocity);
                open.held = false;
            }
        }
        if (!sessionNotes_.empty()) {
            if (connection_ != nullptr &&
                connection_->SendNotification(kind::kMidiNotes,
                                              BuildMidiNotesPayload(sessionId_, sessionNotes_))) {
                sent = static_cast<int>(sessionNotes_.size());
            } else {
                // The peer is gone or the write failed. The notes are not resent: the session
                // is over, and the response below tells OpenUtau what it did not receive.
                BRIDGE_WARN("Could not send %zu recorded notes; the connection is not usable.",
                            sessionNotes_.size());
            }
        }
    }
    BRIDGE_INFO("Recording session %s closed: %zu captured, %d sent, commit=%s.",
                sessionId_.c_str(), sessionNotes_.size(), sent, request.commit ? "true" : "false");
    sessionNotes_.clear();
    sessionId_.clear();
    return sent;
}

UiState Session::UiCopy() const {
    UiState state;
    state.connected = connected_.load();
    state.port = listener_.Port();
    state.trackNo = trackNo_.load();
    state.hasTempo = hasTempo_.load();
    state.tempo = tempo_.load();
    state.playing = playing_.load();
    std::lock_guard<std::mutex> lock(uiMutex_);
    state.projectName = projectName_;
    state.projectSaved = projectSaved_;
    state.tracks = uiTracks_;
    return state;
}

}  // namespace bridge
