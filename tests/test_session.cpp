#include "session.h"

#include "audio_store.h"
#include "bridge_entry.h"
#include "clock.h"
#include "frame.h"
#include "hash.h"
#include "loopback.h"
#include "messages.h"
#include "reader.h"
#include "temp_dir.h"

#include <clap/clap.h>
#include <doctest.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using bridge::ControlKind;
using bridge::ControlLine;
using bridge::FrameReader;
using bridge::ReadStatus;
using bridge::Session;
using bridge::SocketStream;
using bridge::test::FilesIn;
using bridge::test::kWaitMs;
using bridge::test::ReadAll;
using bridge::test::TempDir;
using bridge::test::WirePcm;
using bridge::test::WriteLine;

namespace fs = std::filesystem;
namespace kind = bridge::kind;

namespace {

/// The test playing OpenUtau: it dials the advertised port and speaks the protocol by hand, so
/// nothing between the two sides is simulated.
class FakeOpenUtau {
public:
    bool Connect(int port) {
        stream_ = bridge::ConnectLoopback(port);
        if (stream_ == nullptr) {
            return false;
        }
        reader_ = std::make_unique<FrameReader>(stream_.get());
        return true;
    }

    bool Send(const std::string &line) { return WriteLine(stream_.get(), line); }

    bool SendFrame(const std::string &hash, const std::vector<uint8_t> &pcm) {
        std::string header = bridge::BuildFrameHeader(hash, pcm.size());
        return stream_->Write(header.data(), header.size()) &&
               stream_->Write(pcm.data(), pcm.size());
    }

    /// The next line that is not a heartbeat. Kind Unknown on timeout, which no test expects.
    ControlLine ReadControl(int timeoutMs = kWaitMs) {
        std::string line;
        while (reader_->ReadLine(&line, timeoutMs) == ReadStatus::Ok) {
            ControlLine control = bridge::ParseControlLine(line);
            if (control.kind == ControlKind::Notification && control.name == kind::kPing) {
                continue;
            }
            return control;
        }
        return ControlLine{};
    }

private:
    std::unique_ptr<SocketStream> stream_;
    std::unique_ptr<FrameReader> reader_;
};

std::string HashOf(const std::vector<uint8_t> &pcm) {
    return bridge::FormatHash(bridge::Xxh64(pcm.data(), pcm.size()));
}

/// `"port":<n>` out of an advertisement, without a JSON parser: nlohmann is private to
/// messages.cpp, and a test that reads the file the way a stranger would is the point here.
int PortIn(const std::string &json) {
    size_t at = json.find("\"port\":");
    if (at == std::string::npos) {
        return 0;
    }
    return std::atoi(json.c_str() + at + 7);
}

std::string LayoutOf(int trackNo, double startMs, const std::string &hash) {
    return R"({"trackNo":)" + std::to_string(trackNo) + R"(,"startMs":)" +
           std::to_string(startMs) + R"(,"endMs":)" + std::to_string(startMs + 1000.0) +
           R"(,"audioHash":")" + hash + R"("})";
}

/// One block of output.
struct Block {
    std::vector<float> left;
    std::vector<float> right;

    explicit Block(size_t frames) : left(frames, 0.0f), right(frames, 0.0f) {}

    void Render(Session &session, int64_t fromFrame) {
        session.Render(fromFrame, left.size(), left.data(), right.data());
    }
};

/// The worker publishes a snapshot on its own schedule, so a render is retried until the block
/// looks the way the test is waiting for. False if it never does, which is a failure and not a
/// slow machine.
template <typename Ready>
bool RenderUntil(Session &session, int64_t fromFrame, Block *block, Ready ready) {
    int64_t deadline = bridge::NowMs() + kWaitMs;
    while (bridge::NowMs() < deadline) {
        block->Render(session, fromFrame);
        if (ready(*block)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

/// Polls a condition the worker thread is responsible for. False if it never held, which is a
/// failure rather than a slow machine.
template <typename Ready>
bool WaitUntil(Ready ready) {
    int64_t deadline = bridge::NowMs() + kWaitMs;
    while (bridge::NowMs() < deadline) {
        if (ready()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

bool WaitUntilDisconnected(const Session &session) {
    return WaitUntil([&session] { return !session.IsConnected(); });
}
}  // namespace

TEST_CASE("A session is found through its advertisement and plays what OpenUtau sends it") {
    // The milestone criterion with the real plumbing behind it: discovery file, socket, protocol,
    // store, snapshot and mixer, driven by a client that is told nothing it could not read itself.
    TempDir dir;
    std::vector<float> left = {0.25f, -0.5f, 0.75f, -1.0f};
    std::vector<float> right = {-0.25f, 0.5f, -0.75f, 1.0f};
    std::vector<uint8_t> pcm = WirePcm(left, right);
    std::string hash = HashOf(pcm);

    Session session(dir.path);

    session.ListenDirectly();
    // The wire rate, so what comes out is what went in rather than a resampling of it.
    session.SetHostSampleRate(44100.0);
    session.SetTrackNo(0);
    REQUIRE(session.Start());
    REQUIRE(session.Port() != 0);

    std::vector<fs::path> advertised = FilesIn(dir.path);
    REQUIRE(advertised.size() == 1);
    int port = PortIn(ReadAll(advertised[0]));
    CHECK(port == session.Port());

    FakeOpenUtau utau;
    REQUIRE(utau.Connect(port));

    REQUIRE(utau.Send(
        bridge::BuildRequestLine("c-1", kind::kInit, R"({"ustx":"name: project"})")));
    ControlLine ack = utau.ReadControl();
    REQUIRE(ack.kind == ControlKind::Response);
    CHECK(ack.uuid == "c-1");

    // The bridge sends the rendered part unchanged; the DAW owns gain and pan.
    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks,
        R"({"tracks":[{"name":"Lead","volume":-24,"pan":100,"muted":true}]})")));

    REQUIRE(utau.Send(bridge::BuildRequestLine("c-2", kind::kUpdatePartLayout,
                                              R"({"parts":[)" + LayoutOf(0, 1000.0, hash) +
                                                  R"(]})")));
    ControlLine layoutAck = utau.ReadControl();
    REQUIRE(layoutAck.kind == ControlKind::Response);
    CHECK(layoutAck.payload.find(hash) != std::string::npos);  // Nothing is held yet.

    ControlLine pull = utau.ReadControl();
    REQUIRE(pull.kind == ControlKind::Request);
    CHECK(pull.name == kind::kGetAudio);
    CHECK(pull.payload.find(hash) != std::string::npos);
    REQUIRE(utau.SendFrame(hash, pcm));

    // The part plays one second in, which at the wire rate is frame 44100.
    Block block(4);
    REQUIRE(RenderUntil(session, 44100, &block,
                        [](const Block &out) { return out.left[0] != 0.0f; }));
    CHECK(block.left == left);
    CHECK(block.right == right);

    Block elsewhere(4);
    elsewhere.Render(session, 0);
    CHECK(elsewhere.left == std::vector<float>(4, 0.0f));

    // The transport, which is the only thing the plugin brings up unprompted.
    session.NoteTransport(false, 0.0, false, false, 0.0);
    session.NoteTransport(true, 1.0, true, false, 0.0);
    ControlLine started = utau.ReadControl();
    CHECK(started.kind == ControlKind::Notification);
    CHECK(started.name == kind::kPlaybackStarted);
    // Still playing is not a start: an edge is a change, not a state. The playhead now
    // streams while playing, so everything but a second start is tolerated here.
    session.NoteTransport(true, 1.01, true, false, 0.0);
    bool anotherStart = false;
    int64_t edgeDeadline = bridge::NowMs() + 400;
    while (bridge::NowMs() < edgeDeadline) {
        ControlLine line = utau.ReadControl(50);
        if (line.kind == ControlKind::Notification && line.name == kind::kPlaybackStarted) {
            anotherStart = true;
            break;
        }
    }
    CHECK_FALSE(anotherStart);

    REQUIRE(utau.Send("close"));
    CHECK(WaitUntilDisconnected(session));
    // The audio outlives the connection on purpose: a project whose editor has been closed is
    // still a project the DAW can play and mix.
    Block afterwards(4);
    afterwards.Render(session, 44100);
    CHECK(afterwards.left == left);

    session.Stop();
    CHECK(FilesIn(dir.path).empty());  // An instance that is gone must not be found.
}

TEST_CASE("Retargeting the instance to another track changes what it plays") {
    TempDir dir;
    std::vector<uint8_t> mine = WirePcm({0.5f, 0.5f}, {0.5f, 0.5f});
    std::vector<uint8_t> theirs = WirePcm({-0.25f, -0.25f}, {-0.25f, -0.25f});
    std::string mineHash = HashOf(mine);
    std::string theirsHash = HashOf(theirs);

    Session session(dir.path);

    session.ListenDirectly();
    session.SetHostSampleRate(44100.0);
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));

    // No `init` here: the plugin does not gate a layout on it, and this case is about the track
    // index rather than the handshake.
    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks,
        R"({"tracks":[{"name":"A","volume":0,"pan":-100},)"
        R"({"name":"B","volume":0,"pan":-100}]})")));
    REQUIRE(utau.Send(bridge::BuildRequestLine(
        "c-1", kind::kUpdatePartLayout,
        R"({"parts":[)" + LayoutOf(0, 0.0, mineHash) + "," + LayoutOf(1, 0.0, theirsHash) +
            R"(]})")));
    ControlLine ack = utau.ReadControl();
    REQUIRE(ack.kind == ControlKind::Response);

    // Both parts are missing and §6.2 allows one pull at a time, so the queue drains in order.
    for (int i = 0; i < 2; i++) {
        ControlLine pull = utau.ReadControl();
        REQUIRE(pull.name == kind::kGetAudio);
        if (pull.payload.find(mineHash) != std::string::npos) {
            REQUIRE(utau.SendFrame(mineHash, mine));
        } else {
            REQUIRE(pull.payload.find(theirsHash) != std::string::npos);
            REQUIRE(utau.SendFrame(theirsHash, theirs));
        }
    }

    Block first(2);
    REQUIRE(RenderUntil(session, 0, &first,
                        [](const Block &out) { return out.left[0] == 0.5f; }));

    session.SetTrackNo(1);
    // The same layout at the same position: only which track this instance answers for changed,
    // and the other track's part was already held, so nothing is pulled again.
    Block second(2);
    REQUIRE(RenderUntil(session, 0, &second,
                        [](const Block &out) { return out.left[0] == -0.25f; }));
    CHECK(second.left == std::vector<float>{-0.25f, -0.25f});

    session.Stop();
}

TEST_CASE("A host sample-rate change makes the session ask for every part again") {
    // Clips are converted on arrival, so a rate change invalidates all of them at once, and §6.2
    // has no message for asking OpenUtau to re-send a layout: the hashes are the whole request.
    TempDir dir;
    std::vector<float> flat(512, 0.5f);
    std::vector<uint8_t> pcm = WirePcm(flat, flat);
    std::string hash = HashOf(pcm);

    Session session(dir.path);

    session.ListenDirectly();
    session.SetHostSampleRate(44100.0);
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));

    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks, R"({"tracks":[{"name":"Lead","volume":0,"pan":-100}]})")));
    REQUIRE(utau.Send(bridge::BuildRequestLine("c-1", kind::kUpdatePartLayout,
                                              R"({"parts":[)" + LayoutOf(0, 0.0, hash) +
                                                  R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.ReadControl().name == kind::kGetAudio);
    REQUIRE(utau.SendFrame(hash, pcm));

    Block atWireRate(4);
    REQUIRE(RenderUntil(session, 0, &atWireRate,
                        [](const Block &out) { return out.left[3] == 0.5f; }));

    session.SetHostSampleRate(48000.0);
    ControlLine again = utau.ReadControl();
    CHECK(again.name == kind::kGetAudio);
    CHECK(again.payload.find(hash) != std::string::npos);
    REQUIRE(utau.SendFrame(hash, pcm));

    // Converted this time, so the level is what is checked, and past the resampler's settling.
    Block atHostRate(256);
    REQUIRE(RenderUntil(session, 0, &atHostRate,
                        [](const Block &out) { return out.left[200] > 0.4f; }));
    CHECK(atHostRate.left[200] == doctest::Approx(0.5).epsilon(0.02));
    CHECK(atHostRate.right[200] == doctest::Approx(0.5).epsilon(0.02));

    session.Stop();
}

TEST_CASE("The transport is reported upstream and project info reaches the window") {
    // v1.1: the playhead and bpm notifications, throttled by the worker, and the
    // updateProjectInfo snapshot the info window reads.
    TempDir dir;
    Session session(dir.path);
    session.ListenDirectly();
    session.SetHostSampleRate(44100.0);
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));

    // Reads past anything that is not the wanted notification (heartbeats, playbackStarted,
    // and the playhead's own repeats while playing).
    auto ReadUntil = [&](const char *kindName, const std::string &needle) {
        int64_t deadline = bridge::NowMs() + kWaitMs;
        while (bridge::NowMs() < deadline) {
            ControlLine line = utau.ReadControl(100);
            if (line.kind == ControlKind::Notification && line.name == kindName &&
                (needle.empty() || line.payload.find(needle) != std::string::npos)) {
                return line;
            }
        }
        return ControlLine{};
    };

    // Project info is window state, not mixer state: it changes what UiCopy shows.
    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateProjectInfo, R"({"name":"my song","saved":true})")));
    REQUIRE(WaitUntil([&session] {
        bridge::UiState state = session.UiCopy();
        return state.projectName == "my song" && state.projectSaved;
    }));

    // A parked transport with a position: the first report is a state change, and the tempo
    // has never been sent.
    session.NoteTransport(true, 2.0, false, true, 120.0);
    ControlLine playhead = ReadUntil(kind::kPlayhead, "\"positionMs\":2000");
    CHECK(playhead.payload.find("\"playing\":false") != std::string::npos);
    ControlLine bpm = ReadUntil(kind::kBpm, "120");
    CHECK(bpm.name == kind::kBpm);

    // Parked at the same place is not news.
    session.NoteTransport(true, 2.0, false, true, 120.0);
    CHECK(utau.ReadControl(300).kind == ControlKind::Unknown);

    // A scrub is.
    session.NoteTransport(true, 5.0, false, true, 120.0);
    ReadUntil(kind::kPlayhead, "\"positionMs\":5000");

    // Playing reports continuously, at the throttle's pace rather than on every poll.
    session.NoteTransport(true, 5.0, true, true, 120.0);
    playhead = ReadUntil(kind::kPlayhead, "\"playing\":true");
    bool saw6000 = WaitUntil([&] {
        session.NoteTransport(true, 6.0, true, true, 120.0);
        ControlLine line = utau.ReadControl(50);
        return line.kind == ControlKind::Notification && line.name == kind::kPlayhead &&
               line.payload.find("\"positionMs\":6000") != std::string::npos;
    });
    CHECK(saw6000);

    // Tempo changes are reported; sub-epsilon ones are not.
    session.NoteTransport(true, 6.0, true, true, 137.5);
    ReadUntil(kind::kBpm, "137.5");
    session.NoteTransport(true, 6.0, false, true, 137.505);  // Stops, to silence the playhead.
    ReadUntil(kind::kPlayhead, "");                          // The stop itself is a change.
    session.NoteTransport(true, 6.0, false, true, 137.505);
    CHECK(utau.ReadControl(300).kind == ControlKind::Unknown);

    session.Stop();
}

TEST_CASE("A bounce waits for audio a playback would have rendered as silence") {
    // The difference between the two modes is the whole point: real time cannot wait, and a
    // bounce runs through the project far faster than OpenUtau can send it, so it must.
    TempDir dir;
    std::vector<uint8_t> pcm = WirePcm({0.5f, 0.5f}, {0.5f, 0.5f});
    std::string hash = HashOf(pcm);

    Session session(dir.path);

    session.ListenDirectly();
    session.SetHostSampleRate(44100.0);
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));

    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks, R"({"tracks":[{"name":"Lead","volume":0,"pan":-100}]})")));
    REQUIRE(utau.Send(bridge::BuildRequestLine("c-1", kind::kUpdatePartLayout,
                                              R"({"parts":[)" + LayoutOf(0, 0.0, hash) +
                                                  R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.ReadControl().name == kind::kGetAudio);
    // The frame is deliberately withheld: this is the state a bounce must not render through.
    REQUIRE(WaitUntil([&session] { return !session.IsSynced(); }));

    SUBCASE("in real time the block is silent immediately") {
        int64_t before = bridge::NowMs();
        Block live(2);
        live.Render(session, 0);
        CHECK(bridge::NowMs() - before < 1000);  // Nothing like the offline budget.
        CHECK(live.left == std::vector<float>(2, 0.0f));
    }

    SUBCASE("offline it waits, and then renders what arrived") {
        session.SetOffline(true);
        std::thread late([&utau, &hash, &pcm] {
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            utau.SendFrame(hash, pcm);
        });

        Block bounced(2);
        bounced.Render(session, 0);
        late.join();

        CHECK(session.IsSynced());
        CHECK(bounced.left == std::vector<float>(2, 0.5f));
    }

    SUBCASE("offline with nobody connected does not wait at all") {
        // Waiting for a part that no longer has anywhere to come from would stall a bounce for
        // its whole budget on every block.
        REQUIRE(utau.Send("close"));
        REQUIRE(WaitUntilDisconnected(session));
        session.SetOffline(true);

        int64_t before = bridge::NowMs();
        Block bounced(2);
        bounced.Render(session, 0);
        CHECK(bridge::NowMs() - before < 1000);
        CHECK(bounced.left == std::vector<float>(2, 0.0f));
    }

    session.Stop();
}

TEST_CASE("Track metadata and the picker's request path reach the window") {
    // v1.2: updateTracks carries singer/engine per track, the window reads them out of
    // UiCopy, and a pick made in the window changes the routing immediately while leaving
    // exactly one pending request for the plugin to report to the host.
    TempDir dir;
    Session session(dir.path);
    session.ListenDirectly();
    session.SetHostSampleRate(44100.0);
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));

    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks,
        R"({"tracks":[{"name":"Lead","singer":"Kikyo","engine":"DIFFSINGER"},)"
        R"({"name":"Harmony"}]})")));
    REQUIRE(WaitUntil([&session] {
        bridge::UiState state = session.UiCopy();
        return state.tracks.size() == 2 && state.tracks[0].singer == "Kikyo" &&
               state.tracks[0].engine == "DIFFSINGER" && state.tracks[1].singer.empty();
    }));

    // The host set the track: no pending request may exist, so nothing would be echoed.
    session.SetTrackNo(1);
    CHECK_FALSE(session.ConsumeTrackRequest());

    // The picker set the track: the routing follows at once, and the plugin consumes the
    // request exactly once before it goes quiet again.
    session.RequestTrackNo(0);
    CHECK(session.TrackNo() == 0);
    CHECK(session.ConsumeTrackRequest());
    CHECK_FALSE(session.ConsumeTrackRequest());

    session.Stop();
}

TEST_CASE("A host pick supersedes a pending GUI request; a refused report stays armed") {
    Session session;
    // No sockets here: the request lifecycle is atomic state, not connection behavior.

    // The regression from review round 2: the window picked, then the host's own
    // parameter event arrived before the plugin could report. The pending request must
    // be dropped, not reported as if the picker had chosen the host's value.
    session.RequestTrackNo(2);
    CHECK(session.HasTrackRequest());
    session.ClearTrackRequest();
    CHECK_FALSE(session.HasTrackRequest());
    CHECK_FALSE(session.ConsumeTrackRequest());
    CHECK(session.TrackNo() == 2);  // The routing still followed the last write.

    // The report path may be refused before its first event lands: peeking must not
    // consume, so the request survives to the next queue visit.
    session.RequestTrackNo(1);
    CHECK(session.HasTrackRequest());
    CHECK(session.HasTrackRequest());
    CHECK(session.ConsumeTrackRequest());
    CHECK_FALSE(session.HasTrackRequest());

    // The picker cannot express a track beyond the parameter's declared range.
    session.RequestTrackNo(999);
    CHECK(session.TrackNo() == bridge::kMaxTrackNo);
    CHECK(session.HasTrackRequest());  // The clamped pick still asks to be reported.
}

TEST_CASE("A rendered part survives instance recreation through the persisted state") {
    TempDir firstDir;
    const std::vector<float> left = {0.125f, -0.25f, 0.5f, -0.75f};
    const std::vector<float> right = {-0.125f, 0.25f, -0.5f, 0.75f};
    const std::vector<uint8_t> pcm = WirePcm(left, right);
    const std::string hash = HashOf(pcm);

    Session first(firstDir.path);
    first.SetHostSampleRate(44100.0);
    first.SetTrackNo(3);
    first.ListenDirectly();
    REQUIRE(first.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(first.Port()));
    REQUIRE(utau.Send(bridge::BuildRequestLine("restore-init", kind::kInit,
                                                R"({"ustx":"restorable"})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.Send(bridge::BuildNotificationLine(
        kind::kUpdateTracks,
        R"({"tracks":[{"name":"Lead"},{"name":"Harmony"},{"name":"Bass"},{"name":"Restored"}]})")));
    REQUIRE(utau.Send(bridge::BuildRequestLine(
        "restore-layout", kind::kUpdatePartLayout,
        std::string(R"({"parts":[)") + LayoutOf(3, 0.0, hash) + R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.ReadControl().kind == ControlKind::Request);
    REQUIRE(utau.SendFrame(hash, pcm));
    Block before(4);
    REQUIRE(RenderUntil(first, 0, &before,
                        [](const Block &out) { return out.left[0] != 0.0f; }));
    CHECK(before.left == left);
    CHECK(before.right == right);

    std::vector<uint8_t> single;
    REQUIRE(WaitUntil([&] {
        std::shared_ptr<const std::vector<uint8_t>> state;
        if (!first.GetPersistedState(state) || !state || state->size() <= 24) return false;
        single = *state;
        return true;
    }));
    CHECK(single.size() > 24);
    REQUIRE(utau.Send(bridge::BuildRequestLine(
        "restore-layout-duplicate", kind::kUpdatePartLayout,
        std::string(R"({"parts":[)") + LayoutOf(3, 0.0, hash) + "," +
            LayoutOf(3, 1000.0, hash) + R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    std::vector<uint8_t> saved;
    REQUIRE(WaitUntil([&] {
        std::shared_ptr<const std::vector<uint8_t>> state;
        if (!first.GetPersistedState(state) || !state || state->size() <= single.size()) return false;
        saved = *state;
        return true;
    }));
    CHECK(saved.size() == single.size() + 28 + hash.size());
    Block secondLocation(4);
    REQUIRE(RenderUntil(first, 44100, &secondLocation,
                        [](const Block &out) { return out.left[0] != 0.0f; }));
    CHECK(secondLocation.left == left);
    CHECK(secondLocation.right == right);
    REQUIRE(utau.Send("close"));
    REQUIRE(WaitUntilDisconnected(first));
    first.Stop();

    TempDir secondDir;
    Session second(secondDir.path);
    second.ListenDirectly();
    REQUIRE(second.Start());
    auto truncated = saved;
    truncated.pop_back();
    CHECK_FALSE(second.QueuePersistedState(truncated));
    REQUIRE(second.QueuePersistedState(saved));
    std::shared_ptr<const std::vector<uint8_t>> queued;
    REQUIRE(second.GetPersistedState(queued));
    REQUIRE(queued);
    CHECK(*queued == saved);
    second.SetHostSampleRate(44100.0);
    REQUIRE(WaitUntil([&] { return second.TrackNo() == 3 && second.IsSynced(); }));
    Block after(4);
    REQUIRE(RenderUntil(second, 0, &after,
                        [](const Block &out) { return out.left[0] != 0.0f; }));
    for (size_t i = 0; i < left.size(); ++i) {
        CHECK(after.left[i] == doctest::Approx(left[i]));
        CHECK(after.right[i] == doctest::Approx(right[i]));
    }
    Block afterSecond(4);
    REQUIRE(RenderUntil(second, 44100, &afterSecond,
                        [](const Block &out) { return out.left[0] != 0.0f; }));
    CHECK(afterSecond.left == left);
    CHECK(afterSecond.right == right);
    second.Stop();
}

TEST_CASE("Persisted state rejects malformed and truncated snapshots") {
    Session session;
    REQUIRE_FALSE(session.QueuePersistedState({}));
    REQUIRE_FALSE(session.QueuePersistedState(std::vector<uint8_t>(7, 0)));
    std::vector<uint8_t> truncatedHeader({'O', 'U', 'S', '2', 1, 0, 0, 0});
    REQUIRE_FALSE(session.QueuePersistedState(truncatedHeader));
}

TEST_CASE("A layout with missing rendered audio cannot be saved as silence") {
    TempDir dir;
    Session session(dir.path);
    session.SetHostSampleRate(44100.0);
    session.ListenDirectly();
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));
    const std::vector<float> seedLeft = {0.25f, -0.5f};
    const std::vector<float> seedRight = {-0.25f, 0.5f};
    const std::vector<uint8_t> seedPcm = WirePcm(seedLeft, seedRight);
    const std::string seedHash = HashOf(seedPcm);
    REQUIRE(utau.Send(bridge::BuildRequestLine("missing-init", kind::kInit,
                                                R"({"ustx":"missing-test"})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.Send(bridge::BuildRequestLine(
        "seed-layout", kind::kUpdatePartLayout,
        std::string(R"({"parts":[)") + LayoutOf(0, 0.0, seedHash) + R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    REQUIRE(utau.ReadControl().kind == ControlKind::Request);
    REQUIRE(utau.SendFrame(seedHash, seedPcm));
    std::shared_ptr<const std::vector<uint8_t>> previous;
    REQUIRE(WaitUntil([&] {
        return session.GetPersistedState(previous) && previous && previous->size() > 24;
    }));
    const auto replacement = WirePcm(seedRight, seedLeft);
    const std::string missing = HashOf(replacement);
    REQUIRE(utau.Send(bridge::BuildRequestLine(
        "missing-layout", kind::kUpdatePartLayout,
        std::string(R"({"parts":[)") + LayoutOf(0, 0.0, missing) + R"(]})")));
    REQUIRE(utau.ReadControl().kind == ControlKind::Response);
    auto attempted = previous;
    REQUIRE(WaitUntil([&] { return !session.GetPersistedState(attempted); }));
    CHECK(attempted == previous);
    REQUIRE(utau.ReadControl().kind == ControlKind::Request);
    REQUIRE(utau.SendFrame(missing, replacement));
    REQUIRE(WaitUntil([&] {
        return session.GetPersistedState(attempted) && attempted && *attempted != *previous;
    }));
    session.Stop();
}

namespace {

template <class T> void AppendPod(std::vector<uint8_t> &out, T v) {
    const auto *p = reinterpret_cast<const uint8_t *>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}

void AppendStr(std::vector<uint8_t> &out, const std::string &s) {
    out.insert(out.end(), s.begin(), s.end());
}

uint32_t ReadU32(const std::vector<uint8_t> &buf, size_t at) {
    uint32_t v = 0;
    std::memcpy(&v, buf.data() + at, sizeof(v));
    return v;
}

void FinalizeOus2V2(std::vector<uint8_t> &buf) {
    AppendPod(buf, bridge::Xxh64(buf.data(), buf.size()));
}

std::vector<uint8_t> BuildOus2V1(int32_t track, double rate,
                                 const std::vector<std::tuple<int32_t, double, double, std::string,
                                                              std::vector<float>, std::vector<float>>> &parts) {
    std::vector<uint8_t> out;
    const char tag[] = {'O', 'U', 'S', '2'};
    out.insert(out.end(), tag, tag + 4);
    AppendPod(out, uint32_t{1});
    AppendPod(out, track);
    AppendPod(out, rate);
    AppendPod(out, static_cast<uint32_t>(parts.size()));
    for (const auto &[partTrack, startMs, endMs, hash, left, right] : parts) {
        REQUIRE(left.size() == right.size());
        AppendPod(out, partTrack);
        AppendPod(out, startMs);
        AppendPod(out, endMs);
        AppendPod(out, static_cast<uint32_t>(hash.size()));
        AppendStr(out, hash);
        AppendPod(out, static_cast<uint32_t>(left.size()));
        for (size_t i = 0; i < left.size(); ++i) {
            AppendPod(out, left[i]);
            AppendPod(out, right[i]);
        }
    }
    return out;
}

std::vector<float> SynthVocal(size_t frames, double rate, bool quantize16) {
    std::vector<float> out(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / rate;
        const double vib = 261.63 + 5.0 * std::sin(2.0 * 3.14159265358979323846 * 5.0 * t);
        const double env = 0.5 * (0.55 + 0.45 * std::sin(2.0 * 3.14159265358979323846 * 1.3 * t));
        double s = 0.0;
        for (int h = 1; h <= 5; ++h) {
            s += (1.0 / (h * h)) * std::sin(2.0 * 3.14159265358979323846 * vib * h * t);
        }
        float v = static_cast<float>(env * s);
        if (quantize16) {
            v = static_cast<float>(std::lrint(std::clamp(v, -1.0f, 1.0f) * 32767.0f)) / 32768.0f;
        }
        out[i] = v;
    }
    return out;
}

struct VecIStream {
    clap_istream_t stream;
    const std::vector<uint8_t> *data;
    size_t pos = 0;

    static int64_t Read(const clap_istream_t *s, void *buffer, uint64_t size) {
        auto *self = static_cast<VecIStream *>(s->ctx);
        if (self->pos >= self->data->size()) return 0;
        const size_t n = std::min<size_t>(static_cast<size_t>(size), self->data->size() - self->pos);
        std::memcpy(buffer, self->data->data() + self->pos, n);
        self->pos += n;
        return static_cast<int64_t>(n);
    }
};

struct VecOStream {
    clap_ostream_t stream;
    std::vector<uint8_t> data;

    static int64_t Write(const clap_ostream_t *s, const void *buffer, uint64_t size) {
        auto *self = static_cast<VecOStream *>(s->ctx);
        const auto *bytes = static_cast<const uint8_t *>(buffer);
        self->data.insert(self->data.end(), bytes, bytes + static_cast<size_t>(size));
        return static_cast<int64_t>(size);
    }
};

std::vector<uint8_t> WrapOubrV2(const std::vector<uint8_t> &inner, uint32_t declaredSize) {
    std::vector<uint8_t> out = {'O', 'U', 'B', 'R'};
    AppendPod(out, uint32_t{2});
    AppendPod(out, declaredSize);
    out.insert(out.end(), inner.begin(), inner.end());
    return out;
}

std::vector<uint8_t> WrapOubrV1(int32_t track) {
    std::vector<uint8_t> out = {'O', 'U', 'B', 'R'};
    AppendPod(out, uint32_t{1});
    AppendPod(out, track);
    return out;
}

bool ExactBitsEqual(const std::vector<float> &a, const std::vector<float> &b) {
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

bool SendVocalPart(Session &session, FakeOpenUtau &utau, const std::string &reqId,
                   int trackNo, const std::vector<uint8_t> &pcm, const std::string &hash) {
    if (!utau.Send(bridge::BuildNotificationLine(
            kind::kUpdateTracks,
            R"({"tracks":[{"name":"T0"},{"name":"T1"},{"name":"T2"},{"name":"T3"}]})"))) {
        return false;
    }
    if (!utau.Send(bridge::BuildRequestLine(
            reqId, kind::kUpdatePartLayout,
            std::string(R"({"parts":[)") + LayoutOf(trackNo, 0.0, hash) + R"(]})"))) {
        return false;
    }
    if (utau.ReadControl().kind != ControlKind::Response) return false;
    if (utau.ReadControl().kind != ControlKind::Request) return false;
    return utau.SendFrame(hash, pcm);
}

}  // namespace

TEST_CASE("Session persists vocal audio losslessly as OUS2 v2 with strong compression and cache reuse") {
    static_assert(bridge::kPersistLimit == 1024u * 1024u * 1024u);

    TempDir dir1;
    const auto vocal = SynthVocal(88200, 44100.0, true);
    std::vector<float> left;
    std::vector<float> right;
    left.reserve(vocal.size() + 44100);
    left.insert(left.end(), 22050, 0.0f);
    left.insert(left.end(), vocal.begin(), vocal.end());
    left.insert(left.end(), 22050, 0.0f);
    right = left;
    const auto pcm = WirePcm(left, right);
    const auto hash = HashOf(pcm);

    Session s1(dir1.path);
    s1.SetHostSampleRate(44100.0);
    s1.SetTrackNo(1);
    s1.ListenDirectly();
    REQUIRE(s1.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(s1.Port()));
    REQUIRE(SendVocalPart(s1, utau, "comp-1", 1, pcm, hash));

    std::shared_ptr<const std::vector<uint8_t>> saved;
    REQUIRE(WaitUntil([&] {
        return s1.GetPersistedState(saved) && saved && saved->size() > 32;
    }));
    REQUIRE(std::memcmp(saved->data(), "OUS2", 4) == 0);
    CHECK(ReadU32(*saved, 4) == 2u);
    CHECK(saved->size() * 5 < pcm.size());  // < 20% of raw stereo float32

    // Save a new route before activation, then validate the v2 checksum on re-load.
    {
        TempDir dir;
        Session pending(dir.path);
        REQUIRE(pending.QueuePersistedState(*saved));
        pending.SetTrackNo(2);
        std::shared_ptr<const std::vector<uint8_t>> rerouted;
        REQUIRE(pending.GetPersistedState(rerouted, true));
        REQUIRE(rerouted);
        CHECK(ReadU32(*saved, 8) == 1u);
        REQUIRE(pending.QueuePersistedState(*rerouted));
        CHECK(pending.TrackNo() == 2);
        pending.SetTrackNo(1);
        REQUIRE(pending.GetPersistedState(rerouted, true));
        REQUIRE(rerouted);
        CHECK(*rerouted == *saved);
    }

    // Changing track triggers re-serialization reusing the cached compressed clip bytes.
    const auto firstSize = saved->size();
    s1.SetTrackNo(2);
    std::shared_ptr<const std::vector<uint8_t>> resaved;
    REQUIRE(WaitUntil([&] {
        return s1.GetPersistedState(resaved) && resaved && resaved->size() == firstSize &&
               *resaved != *saved;
    }));
    CHECK(ReadU32(*resaved, 4) == 2u);
    s1.SetTrackNo(1);
    REQUIRE(WaitUntil([&] {
        return s1.GetPersistedState(saved) && saved && saved->size() == firstSize &&
               ReadU32(*saved, 8) == 1u;
    }));
    REQUIRE(utau.Send("close"));
    REQUIRE(WaitUntilDisconnected(s1));
    s1.Stop();

    // Restore into a fresh session at the same rate: bit-exact match.
    TempDir dir2;
    Session s2(dir2.path);
    s2.ListenDirectly();
    REQUIRE(s2.Start());
    REQUIRE(s2.QueuePersistedState(*saved));
    s2.SetHostSampleRate(44100.0);
    REQUIRE(WaitUntil([&] { return s2.TrackNo() == 1 && s2.IsSynced(); }));
    Block rendered(left.size());
    REQUIRE(RenderUntil(s2, 0, &rendered,
                        [&](const Block &b) { return b.left[22050 + 100] == left[22050 + 100]; }));
    CHECK(ExactBitsEqual(rendered.left, left));
    CHECK(ExactBitsEqual(rendered.right, right));
    s2.Stop();

    // Restore into a fresh session at a different rate (48 kHz): resamples cleanly.
    TempDir dir3;
    Session s3(dir3.path);
    s3.ListenDirectly();
    REQUIRE(s3.Start());
    REQUIRE(s3.QueuePersistedState(*saved));
    s3.SetHostSampleRate(48000.0);
    REQUIRE(WaitUntil([&] { return s3.TrackNo() == 1 && s3.IsSynced(); }));
    const size_t expectedFrames = static_cast<size_t>(
        std::ceil(static_cast<double>(left.size()) * 48000.0 / 44100.0));
    Block rendered48(expectedFrames);
    REQUIRE(RenderUntil(s3, 0, &rendered48,
                        [](const Block &b) { return std::fabs(b.left[24100]) > 0.01f; }));
    double sumSq = 0.0;
    for (size_t i = 26000; i < 40000; ++i) {
        sumSq += static_cast<double>(rendered48.left[i]) * rendered48.left[i];
    }
    CHECK(std::sqrt(sumSq / 14000.0) > 0.1);
    s3.Stop();
}

TEST_CASE("Session preserves legacy OUS2 v1 loading and upgrades on save") {
    const std::vector<float> left = {0.0f, -0.0f, 0.25f, -0.5f, 0.75f, -1.0f};
    const std::vector<float> right = {-0.0f, 0.0f, -0.25f, 0.5f, -0.75f, 1.0f};
    const std::string hash = HashOf(WirePcm(left, right));

    const auto legacyV1 = BuildOus2V1(
        2, 44100.0,
        {
            {2, 0.0, 1000.0, hash, left, right},
            {2, 1000.0, 2000.0, hash, {}, {}},
        });
    TempDir dir;
    Session session(dir.path);
    session.ListenDirectly();
    REQUIRE(session.Start());
    REQUIRE(session.QueuePersistedState(legacyV1));
    session.SetHostSampleRate(44100.0);
    REQUIRE(WaitUntil([&] { return session.TrackNo() == 2 && session.IsSynced(); }));

    Block first(left.size());
    REQUIRE(RenderUntil(session, 0, &first, [](const Block &b) { return b.left[2] == 0.25f; }));
    // MixTimeline sums into a +0.0f-cleared buffer, so IEEE-754 turns +0.0f + (-0.0f) into +0.0f;
    // verify rendered equality here and bit-exact preservation (including -0.0f) in the upgraded v2 state below.
    CHECK(first.left == left);
    CHECK(first.right == right);

    Block second(left.size());
    REQUIRE(RenderUntil(session, 44100, &second, [](const Block &b) { return b.left[2] == 0.25f; }));
    CHECK(second.left == left);
    CHECK(second.right == right);

    // After restoring v1, Session auto-upgrades the persisted snapshot to OUS2 v2.
    std::shared_ptr<const std::vector<uint8_t>> upgraded;
    REQUIRE(WaitUntil([&] {
        return session.GetPersistedState(upgraded) && upgraded && upgraded->size() >= 32 &&
               ReadU32(*upgraded, 4) == 2u;
    }));
    CHECK(std::memcmp(upgraded->data(), "OUS2", 4) == 0);
    // Decode the embedded compressed clip payload from the upgraded OUS2 v2 snapshot
    // and verify bit-exact preservation including -0.0f sign bits.
    const size_t payloadLenOffset = 24 + 28 + hash.size();
    REQUIRE(upgraded->size() > payloadLenOffset + 4 + 8);
    const uint32_t payloadLen = ReadU32(*upgraded, payloadLenOffset);
    const auto clipSpan = std::span<const uint8_t>(*upgraded).subspan(payloadLenOffset + 4, payloadLen);
    std::vector<float> decL;
    std::vector<float> decR;
    REQUIRE(bridge::DecodeAudioClip(clipSpan, left.size(), &decL, &decR));
    CHECK(ExactBitsEqual(decL, left));
    CHECK(ExactBitsEqual(decR, right));
    session.Stop();
}

TEST_CASE("CLAP StateLoad and StateSave preserve OUBR v1/v2 compatibility and bounds") {
    const auto *factory = static_cast<const clap_plugin_factory_t *>(
        bridge_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
    REQUIRE(factory != nullptr);
    const clap_plugin_t *plugin = factory->create_plugin(factory, nullptr, "moe.kakaru.openutau-bridge");
    REQUIRE(plugin != nullptr);
    // Do NOT call plugin->init() so no discovery file or GUI is created.
    const auto *stateExt = static_cast<const clap_plugin_state_t *>(
        plugin->get_extension(plugin, CLAP_EXT_STATE));
    const auto *paramsExt = static_cast<const clap_plugin_params_t *>(
        plugin->get_extension(plugin, CLAP_EXT_PARAMS));
    REQUIRE(stateExt != nullptr);
    REQUIRE(paramsExt != nullptr);

    auto loadBytes = [&](const std::vector<uint8_t> &bytes) {
        VecIStream in{{nullptr, VecIStream::Read}, &bytes, 0};
        in.stream.ctx = &in;
        return stateExt->load(plugin, &in.stream);
    };

    // OUBR v1 legacy track.
    REQUIRE(loadBytes(WrapOubrV1(5)));
    double trackVal = -1.0;
    REQUIRE(paramsExt->get_value(plugin, 0, &trackVal));
    CHECK(trackVal == doctest::Approx(5.0));

    // OUBR v2 with OUS2 v1.
    const std::vector<float> l = {0.25f, -0.5f};
    const std::vector<float> r = {-0.25f, 0.5f};
    const auto v1 = BuildOus2V1(4, 44100.0, {{4, 0.0, 100.0, HashOf(WirePcm(l, r)), l, r}});
    REQUIRE(loadBytes(WrapOubrV2(v1, static_cast<uint32_t>(v1.size()))));

    // OUBR v2 with OUS2 v2 (save emits OUBR v2 wrapping OUS2 v2).
    VecOStream saved;
    saved.stream.write = VecOStream::Write;
    saved.stream.ctx = &saved;
    REQUIRE(stateExt->save(plugin, &saved.stream));
    REQUIRE(saved.data.size() > 12);
    CHECK(std::memcmp(saved.data.data(), "OUBR", 4) == 0);
    CHECK(ReadU32(saved.data, 4) == 2u);
    REQUIRE(loadBytes(saved.data));

    // Reject malformed OUBR streams.
    CHECK_FALSE(loadBytes({'B', 'A', 'D', '!', 1, 0, 0, 0, 0, 0, 0, 0}));
    CHECK_FALSE(loadBytes({'O', 'U', 'B', 'R', 9, 0, 0, 0, 0, 0, 0, 0}));
    CHECK_FALSE(loadBytes(WrapOubrV2({}, static_cast<uint32_t>(bridge::kPersistLimit + 1u))));
    CHECK_FALSE(loadBytes(WrapOubrV2({}, 7u)));
    CHECK_FALSE(loadBytes(WrapOubrV2({1, 2, 3, 4}, 100u * 1024u * 1024u)));

    plugin->destroy(plugin);
}

TEST_CASE("Persist limit cannot be raised and compressed audio saves past raw limit while preserving failures") {
    static_assert(bridge::kPersistLimit == 1024u * 1024u * 1024u);

    TempDir dir;
    Session session(dir.path);
    // Attempting to raise above kPersistLimit must clamp to kPersistLimit.
    session.SetPersistLimitForTesting(bridge::kPersistLimit + 1024u);

    const auto vocal = SynthVocal(32768, 44100.0, true);  // 256 KiB raw stereo float32
    const auto vocalPcm = WirePcm(vocal, vocal);
    REQUIRE(vocalPcm.size() == 256u * 1024u);
    const auto vocalHash = HashOf(vocalPcm);

    // Lower limit to 128 KiB: raw PCM (256 KiB) would fail, compressed v2 succeeds!
    const size_t tightLimit = 128u * 1024u;
    session.SetPersistLimitForTesting(tightLimit);
    session.SetHostSampleRate(44100.0);
    session.ListenDirectly();
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));
    REQUIRE(SendVocalPart(session, utau, "lim-vocal", 0, vocalPcm, vocalHash));

    std::shared_ptr<const std::vector<uint8_t>> fitState;
    REQUIRE(WaitUntil([&] {
        return session.GetPersistedState(fitState) && fitState && fitState->size() <= tightLimit;
    }));
    const size_t exactStateSize = fitState->size();
    CHECK(exactStateSize < tightLimit);

    // Exact boundary: limit == exactStateSize succeeds; limit == exactStateSize - 1 fails!
    session.SetPersistLimitForTesting(exactStateSize);
    std::shared_ptr<const std::vector<uint8_t>> exactState;
    REQUIRE(WaitUntil([&] {
        return session.GetPersistedState(exactState) && exactState &&
               exactState->size() == exactStateSize;
    }));

    session.SetPersistLimitForTesting(exactStateSize - 1);
    std::shared_ptr<const std::vector<uint8_t>> overState;
    REQUIRE(WaitUntil([&] { return !session.GetPersistedState(overState); }));

    // Incompressible noise exceeding limit also fails save (persistedUnavailable_ = true).
    session.SetPersistLimitForTesting(tightLimit);
    std::vector<float> noiseL(20000);
    std::vector<float> noiseR(20000);
    uint32_t rng = 0xCAFEBABEu;
    for (size_t i = 0; i < noiseL.size(); ++i) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        noiseL[i] = std::bit_cast<float>(rng);
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        noiseR[i] = std::bit_cast<float>(rng);
    }
    const auto noisePcm = WirePcm(noiseL, noiseR);
    REQUIRE(noisePcm.size() > tightLimit);
    REQUIRE(SendVocalPart(session, utau, "lim-noise", 0, noisePcm, HashOf(noisePcm)));
    REQUIRE(WaitUntil([&] { return !session.GetPersistedState(overState); }));
    session.Stop();
}

TEST_CASE("OUS2 v2 rejects tampered, truncated, invalid-payload, metadata-boundary, and bomb snapshots") {
    TempDir dir;
    Session session(dir.path);
    const auto vocal = SynthVocal(4096, 44100.0, false);
    const auto pcm = WirePcm(vocal, vocal);
    const auto hash = HashOf(pcm);
    session.SetHostSampleRate(44100.0);
    session.ListenDirectly();
    REQUIRE(session.Start());
    FakeOpenUtau utau;
    REQUIRE(utau.Connect(session.Port()));
    REQUIRE(SendVocalPart(session, utau, "tamper", 0, pcm, hash));
    std::shared_ptr<const std::vector<uint8_t>> valid;
    REQUIRE(WaitUntil([&] { return session.GetPersistedState(valid) && valid && valid->size() > 64; }));
    session.Stop();

    Session check;
    REQUIRE(check.QueuePersistedState(*valid));

    // Bit flips in header, metadata, compressed payload, and XXH64 trailer.
    const std::vector<size_t> positions = {0, 4, 8, 16, 24, 32, valid->size() / 2,
                                           valid->size() - 9, valid->size() - 8, valid->size() - 1};
    for (size_t pos : positions) {
        auto bad = *valid;
        bad[pos] ^= 0x01u;
        CHECK_FALSE(check.QueuePersistedState(bad));
    }

    // Truncations and trailing byte.
    for (size_t len : {size_t{0}, size_t{4}, size_t{24}, size_t{31}, valid->size() - 1}) {
        auto trunc = std::vector<uint8_t>(valid->begin(), valid->begin() + len);
        CHECK_FALSE(check.QueuePersistedState(trunc));
    }
    auto trailed = *valid;
    trailed.push_back(0x00);
    CHECK_FALSE(check.QueuePersistedState(trailed));

    // Valid XXH64 checksum with corrupted inner compressed clip payload.
    {
        auto badInner = *valid;
        badInner.resize(badInner.size() - 8);
        badInner.back() ^= 0xFFu;
        FinalizeOus2V2(badInner);
        CHECK_FALSE(check.QueuePersistedState(badInner));
    }

    // Metadata boundary rejections (with valid XXH64 trailer).
    auto makeMetaV2 = [](int32_t track, double rate, uint32_t count, const std::string &h = "",
                         uint32_t frames = 0, const std::vector<uint8_t> &clipPayload = {}) {
        std::vector<uint8_t> buf = {'O', 'U', 'S', '2'};
        AppendPod(buf, uint32_t{2});
        AppendPod(buf, track);
        AppendPod(buf, rate);
        AppendPod(buf, count);
        if (count == 1) {
            AppendPod(buf, int32_t{0});
            AppendPod(buf, 0.0);
            AppendPod(buf, 1000.0);
            AppendPod(buf, static_cast<uint32_t>(h.size()));
            AppendStr(buf, h);
            AppendPod(buf, frames);
            if (frames > 0) {
                AppendPod(buf, static_cast<uint32_t>(clipPayload.size()));
                buf.insert(buf.end(), clipPayload.begin(), clipPayload.end());
            }
        }
        FinalizeOus2V2(buf);
        return buf;
    };
    const std::vector<uint8_t> silencePayload = {1, 0x02};
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(-1, 44100.0, 0)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(bridge::kMaxTrackNo + 1, 44100.0, 0)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(0, 0.0, 1, "h", 10, silencePayload)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(0, 999.0, 0)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(0, 768001.0, 0)));
    CHECK_FALSE(check.QueuePersistedState(
        makeMetaV2(0, std::numeric_limits<double>::quiet_NaN(), 0)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(0, 44100.0, 4097u)));
    CHECK_FALSE(check.QueuePersistedState(makeMetaV2(0, 44100.0, 1, std::string(4097, 'x'))));

    // Decompression bomb 1: single part claiming kMaxRestoredFrames + 1 via kClipAllSilence.
    constexpr uint32_t kMaxRestoredFrames =
        static_cast<uint32_t>(bridge::kMaxRestoredAudioBytes / (2 * sizeof(float)));
    CHECK_FALSE(check.QueuePersistedState(
        makeMetaV2(0, 44100.0, 1, "bomb1", kMaxRestoredFrames + 1u, silencePayload)));

    // Decompression bomb 2: two parts each <= kMaxRestoredFrames whose sum > kMaxRestoredFrames.
    {
        std::vector<uint8_t> bomb2 = {'O', 'U', 'S', '2'};
        AppendPod(bomb2, uint32_t{2});
        AppendPod(bomb2, int32_t{0});
        AppendPod(bomb2, 44100.0);
        AppendPod(bomb2, uint32_t{2});
        const uint32_t halfPlusOne = (kMaxRestoredFrames / 2u) + 1u;
        for (int i = 0; i < 2; ++i) {
            const std::string bh = "b" + std::to_string(i);
            AppendPod(bomb2, int32_t{0});
            AppendPod(bomb2, 0.0);
            AppendPod(bomb2, 1000.0);
            AppendPod(bomb2, static_cast<uint32_t>(bh.size()));
            AppendStr(bomb2, bh);
            AppendPod(bomb2, halfPlusOne);
            AppendPod(bomb2, static_cast<uint32_t>(silencePayload.size()));
            bomb2.insert(bomb2.end(), silencePayload.begin(), silencePayload.end());
        }
        FinalizeOus2V2(bomb2);
        CHECK_FALSE(check.QueuePersistedState(bomb2));
    }
}

TEST_CASE("MIDI stop sends pending notes before its acknowledgement, cancel discards the next take") {
    TempDir dir;
    Session session(dir.path);
    session.ListenDirectly();
    REQUIRE(session.Start());
    FakeOpenUtau peer;
    REQUIRE(peer.Connect(session.Port()));
    REQUIRE(peer.Send(bridge::BuildRequestLine("init", kind::kInit, R"({"ustx":"name: test"})")));
    REQUIRE(peer.ReadControl().uuid == "init");
    for (int take = 1; take <= 2; ++take) {
        REQUIRE(peer.Send(bridge::BuildRequestLine("start", kind::kRecordStart,
            R"({"startMs":500,"endMs":4000,"trackNo":0})")));
        auto started = peer.ReadControl();
        for (int n = 0; n < 8 && started.kind == ControlKind::Notification; ++n) {
            REQUIRE(started.name != kind::kMidiNotes);
            started = peer.ReadControl();
        }
        REQUIRE(started.uuid == "start");
        session.ObserveNote(61, 92, true, 450);
        session.ObserveNote(64, 80, true, 600);
        session.ObserveNote(64, 0, false, 850);
        session.ObserveNote(67, 72, true, 900);
        session.NoteTransport(true, 1.0, true, true, 120);
        REQUIRE(peer.Send(bridge::BuildRequestLine("stop", kind::kRecordStop, take == 1
            ? R"({"sessionId":"r-1","commit":true})" : R"({"sessionId":"r-2","commit":false})")));
        auto nextMessage = [&]() {
            auto msg = peer.ReadControl();
            for (int n = 0; n < 8 && msg.kind == ControlKind::Notification &&
                    (msg.name == kind::kPlayhead || msg.name == kind::kPlaybackStarted ||
                     msg.name == kind::kBpm); ++n) {
                msg = peer.ReadControl();
            }
            return msg;
        };
        if (take == 1) {
            const auto msg = nextMessage();
            REQUIRE(msg.name == kind::kMidiNotes);
            CHECK(msg.payload.find(R"("durationMs":250)") != std::string::npos);
            CHECK(msg.payload.find(R"("durationMs":100)") != std::string::npos);
            CHECK(msg.payload.find(R"("tone":61)") == std::string::npos);
        }
        auto ack = nextMessage();
        CHECK(ack.uuid == "stop");
        CHECK(ack.payload.find(take == 1 ? R"("noteCount":2)" : R"("noteCount":0)") != std::string::npos);
    }
}

TEST_CASE("QueuePersistedState exposes TrackNo immediately and preserves explicit overrides before init") {
    const std::vector<float> left = {0.25f, -0.25f, 0.5f, -0.5f};
    const std::vector<float> right = left;
    const std::string hash = HashOf(WirePcm(left, right));
    const auto savedTrack2 = BuildOus2V1(
        2, 44100.0,
        {
            {2, 0.0, 1000.0, hash, left, right},
        });

    // 1. Immediately visible before SetHostSampleRate().
    {
        TempDir dir;
        Session s(dir.path);
        s.ListenDirectly();
        REQUIRE(s.Start());
        REQUIRE(s.QueuePersistedState(savedTrack2));
        CHECK(s.TrackNo() == 2);
        s.Stop();
    }

    // 2. Explicit SetTrackNo() after QueuePersistedState() and before SetHostSampleRate() wins.
    {
        TempDir dir;
        Session s(dir.path);
        s.ListenDirectly();
        REQUIRE(s.Start());
        REQUIRE(s.QueuePersistedState(savedTrack2));
        CHECK(s.TrackNo() == 2);
        s.SetTrackNo(3);
        CHECK(s.TrackNo() == 3);
        // A host can save again before activating the audio device.
        std::shared_ptr<const std::vector<uint8_t>> immediate;
        REQUIRE(s.GetPersistedState(immediate, true));
        REQUIRE(immediate);
        CHECK(ReadU32(*immediate, 8) == 3u);
        s.SetHostSampleRate(44100.0);
        REQUIRE(WaitUntil([&] { return s.IsSynced(); }));
        CHECK(s.TrackNo() == 3);

        // Updated track must be re-serialized into persisted state.
        std::shared_ptr<const std::vector<uint8_t>> resaved;
        REQUIRE(WaitUntil([&] {
            return s.GetPersistedState(resaved) && resaved && resaved->size() > 16 &&
                   ReadU32(*resaved, 8) == 3u;
        }));
        s.Stop();
    }

    // 3. SetTrackNo() clears IsSynced() until the worker republishes the new track timeline.
    {
        TempDir dir;
        Session s(dir.path);
        s.ListenDirectly();
        REQUIRE(s.Start());
        REQUIRE(s.QueuePersistedState(savedTrack2));
        s.SetHostSampleRate(44100.0);
        REQUIRE(WaitUntil([&] { return s.IsSynced(); }));
        s.SetTrackNo(1);
        CHECK_FALSE(s.IsSynced());
        REQUIRE(WaitUntil([&] { return s.IsSynced() && s.TrackNo() == 1; }));
        s.Stop();
    }
}
