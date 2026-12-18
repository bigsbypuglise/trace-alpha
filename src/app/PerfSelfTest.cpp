// `Trace.exe --perf-selftest=<media>`: the machine-readable baseline.
//
// See the declaration in MainWindow.h for what it is for. Shape notes that
// matter to anyone editing it:
//
//  - IT DRIVES THE SHIPPING ACTIONS AND SERIALISES THE SHIPPING COUNTERS. Play
//    is togglePlayPause() (what Space runs), reverse is startShuttle() (what J
//    runs), a step is stepOneFrame() (what an arrow key runs), a seek is a
//    press and release on the real timeline slider, and a scrub is a drag on
//    it. Nothing here computes a cadence figure of its own: the numbers are
//    the ones the dev HUD prints, read from the same members, so this cannot
//    disagree with a HUD capture of the same run.
//
//  - THE WAIT IS A REAL EVENT LOOP, NOT A SPIN. The scrub selftest spins
//    processEvents() because a drag has no idle time worth modelling. Playback
//    does: its tick is a timer, and a spinning pump would deliver that timer
//    from a hot loop rather than from the idle wait a real run sleeps in, and
//    would bill a whole core to the process under measurement. pump() runs a
//    nested QEventLoop, which is what app.exec() is.
//
//  - EVERY LEG REOPENS THE MEDIA, for the scrub selftest's reason: the open
//    resets the frame cache, the worker counters and the per-media estimates,
//    so each leg is a cleanly-counted sample and the legs can be reordered or
//    run alone (`--perf-legs=`) without changing what any of them measures.
//
//  - SLOW IS NOT A FAILURE. The exit code says whether the run happened, and
//    the comparison script decides what a number means.

#include "app/MainWindow.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QScreen>
#include <QSlider>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <dxgi1_4.h>
#pragma comment(lib, "dxgi.lib")
#endif

#include "core/VideoFrameSource.h"
#include "ui/ViewerWidget.h"

namespace trace::app {

using trace::core::MediaKind;
using trace::core::PlaybackMode;

namespace {

constexpr int kPerfWinW = 1280;
constexpr int kPerfWinH = 760;

double round3(double v) { return std::round(v * 1000.0) / 1000.0; }

// Nearest-rank percentile over a COPY: the callers hand in the live sample
// vectors and those must not be reordered under the HUD.
double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double rank = std::ceil(p * static_cast<double>(v.size()));
    const std::size_t idx =
        static_cast<std::size_t>(std::clamp(rank, 1.0, static_cast<double>(v.size()))) - 1;
    return v[idx];
}

QJsonObject distribution(const std::vector<double>& v) {
    QJsonObject o;
    o["n"] = static_cast<qint64>(v.size());
    if (v.empty()) return o;
    double sum = 0.0;
    double mx = 0.0;
    for (double x : v) {
        sum += x;
        mx = std::max(mx, x);
    }
    o["avg"] = round3(sum / static_cast<double>(v.size()));
    o["p50"] = round3(percentile(v, 0.50));
    o["p95"] = round3(percentile(v, 0.95));
    o["p99"] = round3(percentile(v, 0.99));
    o["max"] = round3(mx);
    return o;
}

struct ProcSample {
    double cpuMs = 0.0;       // user + kernel, whole process
    double workingSetMb = 0.0;
    double peakWorkingSetMb = 0.0;
    double privateMb = 0.0;
    double vramMb = -1.0;     // this process's usage on its adapter; -1 = n/a
};

ProcSample sampleProcess() {
    ProcSample s;
#ifdef Q_OS_WIN
    FILETIME createT, exitT, kernelT, userT;
    if (GetProcessTimes(GetCurrentProcess(), &createT, &exitT, &kernelT, &userT)) {
        const auto toMs = [](const FILETIME& ft) {
            ULARGE_INTEGER u;
            u.LowPart = ft.dwLowDateTime;
            u.HighPart = ft.dwHighDateTime;
            return static_cast<double>(u.QuadPart) / 10000.0;
        };
        s.cpuMs = toMs(kernelT) + toMs(userT);
    }
    PROCESS_MEMORY_COUNTERS_EX pmc;
    ZeroMemory(&pmc, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        const double mb = 1024.0 * 1024.0;
        s.workingSetMb = static_cast<double>(pmc.WorkingSetSize) / mb;
        s.peakWorkingSetMb = static_cast<double>(pmc.PeakWorkingSetSize) / mb;
        s.privateMb = static_cast<double>(pmc.PrivateUsage) / mb;
    }
    // Per-PROCESS video memory, summed over adapters. QueryVideoMemoryInfo
    // answers for the calling process whichever factory asked, so this needs
    // nothing from the renderer and reads 0 on TRACE_RENDERER=cpu, which is the
    // honest answer there.
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                     reinterpret_cast<void**>(&factory))) && factory) {
        double total = 0.0;
        bool any = false;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            IDXGIAdapter3* a3 = nullptr;
            if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3),
                                                  reinterpret_cast<void**>(&a3))) && a3) {
                DXGI_QUERY_VIDEO_MEMORY_INFO info;
                ZeroMemory(&info, sizeof(info));
                if (SUCCEEDED(a3->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                    total += static_cast<double>(info.CurrentUsage) / (1024.0 * 1024.0);
                    any = true;
                }
                a3->Release();
            }
            adapter->Release();
            adapter = nullptr;
        }
        factory->Release();
        if (any) s.vramMb = total;
    }
#endif
    return s;
}

QJsonObject procJson(const ProcSample& begin, const ProcSample& end, double wallMs) {
    QJsonObject o;
    o["working_set_mb"] = round3(end.workingSetMb);
    o["peak_working_set_mb"] = round3(end.peakWorkingSetMb);
    o["private_mb"] = round3(end.privateMb);
    o["vram_mb"] = round3(end.vramMb);
    // Cores' worth of CPU over the leg: 1.0 is one logical processor busy for
    // the whole of it. Whole-process, so it includes the decode workers.
    o["cpu_cores"] = wallMs > 1.0 ? round3((end.cpuMs - begin.cpuMs) / wallMs) : 0.0;
    return o;
}

} // namespace

int MainWindow::runPerfSelfTest(const QString& mediaPath, const QString& outPathArg,
                                double playSeconds, const QStringList& legsArg,
                                double soakMinutes, const QStringList& soakMedia) {
    QJsonObject root;
    root["schema"] = 1;
    root["tool"] = QStringLiteral("trace-perf-selftest");
    root["build"] = QStringLiteral(TRACE_VERSION_STRING);
    root["qt"] = QString::fromLatin1(qVersion());
    root["run_at"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    root["os"] = QSysInfo::prettyProductName();
    root["cpu_count"] = trace::core::VideoDecoderFFmpeg::cpuCount();
    root["play_seconds"] = playSeconds;
    {
        const QScreen* scr = screen();
        QJsonObject s;
        s["name"] = scr ? scr->name() : QStringLiteral("?");
        s["w"] = scr ? scr->geometry().width() : 0;
        s["h"] = scr ? scr->geometry().height() : 0;
        s["hz"] = round3(scr ? scr->refreshRate() : 0.0);
        s["dpr"] = round3(devicePixelRatioF());
        root["screen"] = s;
    }
    {
        // The configuration the run happened under, for the reason the scrub
        // selftest prints it: a result whose environment is invisible cannot
        // be compared with anything.
        QJsonObject e;
        const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        for (const QString& k : env.keys()) {
            if (k.startsWith(QStringLiteral("TRACE_"))) e[k] = env.value(k);
        }
        root["env"] = e;
    }

    const auto finish = [&](int code) {
        root["exit"] = code;
        QString outPath = outPathArg;
        if (outPath.isEmpty()) {
            outPath = QCoreApplication::applicationDirPath() + "/trace-perf-report.json";
        }
        const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
        QFile f(outPath);
        bool wrote = false;
        if (f.open(QIODevice::WriteOnly)) {
            wrote = f.write(bytes) == bytes.size();
            f.close();
        }
        QTextStream out(stdout);
        if (wrote) {
            out << "perf report written to: " << QDir::toNativeSeparators(outPath) << Qt::endl;
        } else {
            // Nowhere to put the file: the report still has to reach someone.
            out << bytes << Qt::endl;
        }
        return code;
    };

    const QFileInfo fi(mediaPath);
    if (mediaPath.isEmpty() || !fi.exists() || !fi.isFile()) {
        root["error"] = QStringLiteral("media not found: ") + mediaPath;
        return finish(6);
    }
    const QString absPath = fi.absoluteFilePath();
    root["media_path"] = QDir::toNativeSeparators(absPath);
    root["media_bytes"] = static_cast<double>(fi.size());

    // ---- the event loop the legs wait in ---------------------------------
    const auto pump = [](double ms) {
        if (ms <= 0.0) return;
        QEventLoop loop;
        QTimer t;
        t.setTimerType(Qt::PreciseTimer);
        t.setSingleShot(true);
        QObject::connect(&t, &QTimer::timeout, &loop, &QEventLoop::quit);
        t.start(static_cast<int>(std::ceil(ms)));
        loop.exec();
    };
    // Returns elapsed ms, or a negative value on timeout. Polls on a 1ms
    // precise timer, so a latency read through it carries up to ~1ms of
    // quantisation and no more.
    const auto waitUntil = [](const std::function<bool()>& done, double timeoutMs) -> double {
        QElapsedTimer clock;
        clock.start();
        if (done()) return 0.0;
        QEventLoop loop;
        QTimer poll;
        poll.setTimerType(Qt::PreciseTimer);
        poll.setInterval(1);
        bool ok = false;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
            if (done()) {
                ok = true;
                loop.quit();
            } else if (static_cast<double>(clock.nsecsElapsed()) / 1e6 >= timeoutMs) {
                loop.quit();
            }
        });
        poll.start();
        loop.exec();
        const double ms = static_cast<double>(clock.nsecsElapsed()) / 1e6;
        return ok ? ms : -ms;
    };
    const auto msSince = [](const QElapsedTimer& t) {
        return static_cast<double>(t.nsecsElapsed()) / 1e6;
    };

    const auto isVideo = [this]() {
        return currentMedia_.has_value() && currentMedia_->kind == MediaKind::VideoFile;
    };
    const auto settled = [this]() {
        return !landingPending_ && !scrubWorker_.busy() && !storageBusy_;
    };
    const auto shownFrame = [&]() -> long long {
        // The delivered frame's OWN index where there is one; the playhead for
        // the media kinds that load synchronously and stamp nothing.
        if (isVideo() && lastDeliveredFrame_ >= 0) return lastDeliveredFrame_;
        return playback_.state().currentFrame;
    };

    // ---- a fresh open ------------------------------------------------------
    struct OpenInfo {
        bool ok = false;
        double openCallMs = 0.0;
        double firstPaintMs = 0.0;
    };
    const auto openFresh = [&]() -> OpenInfo {
        OpenInfo info;
        const long long paintsBefore = viewer_->perfStats().paintCount;
        QElapsedTimer t;
        t.start();
        const bool opened = openPath(absPath);
        info.openCallMs = msSince(t);
        if (!opened || !currentMedia_.has_value()) return info;
        const double painted = waitUntil(
            [&]() { return viewer_->perfStats().paintCount > paintsBefore; }, 5000.0);
        info.firstPaintMs = painted >= 0.0 ? msSince(t) : -1.0;
        pump(200.0);
        // After openPath's section 4 shaping, so it sticks; one fixed logical
        // size on every leg and every file, for the scrub selftest's reason.
        resize(kPerfWinW, kPerfWinH);
        pump(300.0);
        info.ok = true;
        return info;
    };

    const auto nominalFps = [&]() -> double {
        if (isVideo()) return std::max(1.0, videoDecoder_.metadata().fps);
        return frameSource_ ? std::max(1.0, frameSource_->fps()) : 24.0;
    };

    // ---- one playback run's counters, read where the HUD reads them --------
    const auto collectRun = [&](long long startFrame, double wallMs) -> QJsonObject {
        QJsonObject o;
        const double fps = nominalFps();
        const long long frames = playbackFramesPresented_;
        const double spanMs = (firstPresentNs_ >= 0 && lastPresentNs_ > firstPresentNs_)
            ? static_cast<double>(lastPresentNs_ - firstPresentNs_) / 1e6
            : 0.0;
        const double rate = (frames > 1 && spanMs > 0.0)
            ? static_cast<double>(frames - 1) / (spanMs / 1000.0)
            : 0.0;
        o["frames_presented"] = static_cast<qint64>(frames);
        o["span_ms"] = round3(spanMs);
        o["presented_fps"] = round3(rate);
        o["nominal_fps"] = round3(fps);
        o["budget_ms"] = round3(tickFrameDurationMs_);
        // The budget the tick was working to carries the shuttle's speed, so a
        // run's own rate is 1000/budget rather than the source's nominal.
        const double runFps = tickFrameDurationMs_ > 0.0 ? 1000.0 / tickFrameDurationMs_ : fps;
        o["pct_realtime"] = runFps > 0.0 ? round3(100.0 * rate / runFps) : 0.0;
        // Media time held: how far the playhead moved against how far the
        // clock says it should have. Differs from pct_realtime exactly when
        // frames were dropped or skipped to hold the clock.
        const long long moved = std::llabs(playback_.state().currentFrame - startFrame);
        o["frames_advanced"] = static_cast<qint64>(moved);
        o["pct_media"] = (spanMs > 0.0 && fps > 0.0)
            ? round3(100.0 * static_cast<double>(moved) / (spanMs / 1000.0 * fps))
            : 0.0;
        o["speed"] = round3(playback_.state().speed);
        o["mode"] = playback_.state().mode == PlaybackMode::PlayingReverse
            ? QStringLiteral("reverse")
            : (playback_.state().mode == PlaybackMode::PlayingForward
                   ? QStringLiteral("forward") : QStringLiteral("stopped"));
        o["ended_early"] = !playTimer_.isActive();
        o["wall_ms"] = round3(wallMs);

        o["drop_frames"] = static_cast<qint64>(playbackDroppedFrames_);
        o["seq_skip_frames"] = static_cast<qint64>(seqSkippedFrames_);
        o["audio_rep"] = static_cast<qint64>(audioRepeatedFrames_);
        o["audio_skip"] = static_cast<qint64>(audioSkippedFrames_);
        o["tick_late"] = static_cast<qint64>(tickLate_);
        o["tick_stall"] = static_cast<qint64>(tickStalls_);
        o["rephase"] = static_cast<qint64>(presentRephaseCount_);
        o["shuttle_run"] = shuttleRunActive_;
        o["shuttle_starve"] = static_cast<qint64>(shuttleStarves_);
        o["audio_driving"] = audioDriving_;
        o["audio_prime_holds"] = static_cast<qint64>(audioPrimeHolds_);
        o["av_lock_err_frames"] = round3(avLockErrFrames_);
        o["av_lock_err_max_frames"] = round3(avLockErrMaxFrames_);
        o["av_sync_max_ms"] = round3(maxAvSyncMs_);
        if (audio_.isPlaying()) {
            const auto as = audio_.stats();
            o["audio_underruns"] = static_cast<qint64>(as.underruns);
            o["audio_silence_bytes"] = static_cast<qint64>(as.silenceBytes);
        }

        // Present-to-present gaps. `long` is the HUD's own 1.5x bar.
        o["gap_ms"] = distribution(cadenceGapsMs_);
        {
            const double bar = tickFrameDurationMs_ * 1.5;
            long long longGaps = 0;
            double cum = 0.0;
            double firstSecMax = 0.0;
            long long firstSecLong = 0;
            for (double g : cadenceGapsMs_) {
                const bool isLong = bar > 0.0 && g > bar;
                if (isLong) ++longGaps;
                if (cum < 1000.0) {
                    firstSecMax = std::max(firstSecMax, g);
                    if (isLong) ++firstSecLong;
                }
                cum += g;
            }
            o["gap_long"] = static_cast<qint64>(longGaps);
            // WHERE the long gaps fell, as presented-frame ordinals. A beat is
            // regularly spaced and an overrun is not, and a long gap at ordinal
            // 2 or 3 of every run is neither -- it is the start of the run.
            QJsonArray at;
            for (std::size_t i = 0; i < cadenceLongAt_.size() && i < 24; ++i) {
                at.append(static_cast<qint64>(cadenceLongAt_[i]));
            }
            o["gap_long_at"] = at;
            o["gap_first_second_max_ms"] = round3(firstSecMax);
            o["gap_first_second_long"] = static_cast<qint64>(firstSecLong);
        }

        // Handler: the first tick is reported on its own because it is the one
        // that pays for wherever the decoder was left -- a seek and a GOP walk
        // on the UI thread -- and folding it into a p99 hides a one-off 100ms
        // block inside a distribution it does not belong to.
        o["handler_ms"] = distribution(handlerSamplesMs_);
        if (!handlerSamplesMs_.empty()) {
            o["handler_first_ms"] = round3(handlerSamplesMs_.front());
            double rest = 0.0;
            for (std::size_t i = 1; i < handlerSamplesMs_.size(); ++i) {
                rest = std::max(rest, handlerSamplesMs_[i]);
            }
            o["handler_max_after_first_ms"] = round3(rest);
        }
        o["handler_over_budget"] = static_cast<qint64>(handlerOverBudget_);
        o["period_ms"] = distribution(periodSamplesMs_);

        // Per-stage averages since this leg's open. Cumulative, so a leg that
        // seeks before it plays carries the seek's decodes too; the play leg
        // is the one to read these from.
        captureDecoderTelemetry();
        const auto& vp = viewer_->perfStats();
        QJsonObject st;
        if (isVideo()) {
            st["decode_avg_ms"] = round3(hudPerf_.avgDecodeMs);
            st["convert_avg_ms"] = round3(hudPerf_.avgConvertMs);
            st["sws_avg_ms"] = round3(hudPerf_.avgSwsScaleMs);
            st["hwxfer_avg_ms"] = round3(hudPerf_.avgHwTransferMs);
            st["decode_total_avg_ms"] = round3(hudPerf_.avgTotalMs);
            st["seeks"] = static_cast<qint64>(hudPerf_.seekSamples);
            st["seek_avg_ms"] = round3(hudPerf_.avgSeekMs);
            st["cache_bytes_mb"] =
                round3(static_cast<double>(hudPerf_.cacheBytes) / (1024.0 * 1024.0));
            st["overshoot_reseeks"] = static_cast<qint64>(hudPerf_.seekOvershootReseeks);
            st["recov"] = static_cast<qint64>(hudPerf_.recoveredDecodeFailures);
            st["nonref_eligible"] = static_cast<qint64>(hudPerf_.walkNonRefEligible);
            st["nonref_skipped"] = static_cast<qint64>(hudPerf_.walkNonRefSkipped);
        } else {
            st["seq_cache_hits"] = static_cast<qint64>(seqCacheHits_);
            st["seq_cache_misses"] = static_cast<qint64>(seqCacheMisses_);
            st["seq_prefetch_loads"] = static_cast<qint64>(seqPrefetchLoads_);
            st["seq_prefetch_issued"] = static_cast<qint64>(seqPrefetchIssued_);
            st["seq_prefetch_declined"] = static_cast<qint64>(seqPrefetchDeclined_);
            const trace::core::SequenceReadAhead::Stats ra = seqReadAhead_.stats();
            st["seq_readahead"] = sequenceReadAheadActive();
            st["seq_readahead_hits"] = static_cast<qint64>(seqReadAheadHits_);
            st["seq_readahead_workers"] = ra.workers;
            st["seq_readahead_waits"] = static_cast<qint64>(ra.waited);
            st["seq_readahead_wait_avg_ms"] =
                round3(ra.waited > 0 ? ra.waitMsTotal / static_cast<double>(ra.waited) : 0.0);
            st["seq_readahead_wait_max_ms"] = round3(ra.waitMsMax);
            st["seq_readahead_read_avg_ms"] = round3(ra.loadMsAvg);
            st["seq_readahead_read_max_ms"] = round3(ra.loadMsMax);
            st["seq_readahead_dropped"] =
                static_cast<qint64>(ra.droppedStale + ra.droppedUnwanted + ra.evicted);
            st["seq_readahead_frame_mb"] =
                round3(static_cast<double>(ra.frameBytes) / (1024.0 * 1024.0));
        }
        st["upload_avg_ms"] = round3(vp.avgUploadMs);
        st["paint_total_avg_ms"] = round3(vp.avgPaintTotalMs);
        st["update_to_paint_avg_ms"] = round3(vp.avgUpdateToPaintMs);
        st["paints"] = static_cast<qint64>(vp.paintCount);
        st["texture_creates"] = static_cast<qint64>(vp.textureCreates);
        o["stage"] = st;
        return o;
    };

    const auto stopRun = [&]() {
        if (playTimer_.isActive()) togglePlayPause();
        waitUntil(settled, 5000.0);
        pump(100.0);
    };

    // A timeline click: the value arrives first (the absolute set), then the
    // press, then the release -- the order a real groove click delivers them.
    struct Landing {
        double callMs = 0.0;     // time spent INSIDE the calls, i.e. UI block
        double latencyMs = 0.0;  // request -> the frame painted; <0 = timeout
        long long target = -1;
        long long shown = -1;
    };
    const auto clickSeek = [&](long long target) -> Landing {
        Landing l;
        l.target = target;
        QSlider* s = timelineSlider_;
        const long long paintsBefore = viewer_->perfStats().paintCount;
        const auto landed = [&]() {
            return settled() && playback_.state().currentFrame == target
                && viewer_->perfStats().paintCount > paintsBefore;
        };
        QElapsedTimer t;
        t.start();
        s->setValue(static_cast<int>(target));
        s->setSliderDown(true);
        l.callMs = msSince(t);
        // The press is what lands the frame; the release 40ms later is the
        // rest of the click. Timing from the press and WATCHING through the
        // hold is the point -- waiting until after the release to look put a
        // 40ms floor under every landing that had already finished.
        const double held = waitUntil(landed, 40.0);
        double latency = held >= 0.0 ? msSince(t) : -1.0;
        pump(std::max(0.0, 40.0 - msSince(t)));
        QElapsedTimer t2;
        t2.start();
        s->setSliderDown(false);
        l.callMs += msSince(t2);
        const double w = waitUntil(landed, 15000.0);
        if (latency < 0.0 && w >= 0.0) latency = msSince(t);
        l.latencyMs = latency;
        l.shown = shownFrame();
        return l;
    };

    const auto wantLeg = [&](const char* name) {
        return legsArg.isEmpty() || legsArg.contains(QLatin1String(name));
    };

    // ---- the long-session leg ---------------------------------------------
    // Everything else in this file measures one gesture from a fresh open.
    // This one asks the questions those cannot: does memory stay bounded over
    // a long session, do handles and threads come back, and does a landing
    // still land on its frame after the thousandth transition. It cycles the
    // real commands over several media in ONE process -- including the
    // transitions where an ownership bug shows up as a hang or a wrong frame
    // rather than as a slow number: a click during playback, a drag with hard
    // reversals under one press, a shuttle in each direction, and opening the
    // next file while the current one is still playing.
    //
    // Nothing here is a pacing figure and none is reported as one, so this leg
    // is valid on any display.
    if (legsArg.contains(QStringLiteral("soak"))) {
        QStringList media;
        media << absPath;
        for (const QString& m : soakMedia) {
            const QFileInfo mi(m.trimmed());
            if (mi.exists() && mi.isFile()) media << mi.absoluteFilePath();
        }
        const double budgetMs = std::max(0.25, soakMinutes) * 60000.0;
        QElapsedTimer soak;
        soak.start();

        long long cycles = 0, opens = 0, openFailures = 0;
        long long plays = 0, playNoFrame = 0, resumeChecks = 0, resumeFailures = 0;
        long long seeks = 0, seekTimeouts = 0, seekMismatches = 0;
        long long steps = 0, stepTimeouts = 0, stepMismatches = 0;
        long long drags = 0, dragTimeouts = 0, dragMismatches = 0;
        long long shuttles = 0, unsettled = 0;
        long long revToFwdChecks = 0, revToFwdFailures = 0;
        QJsonArray samples;
        QJsonArray faults;
        const auto fault = [&](const QString& what, const QString& path, long long a, long long b) {
            if (faults.size() >= 60) return;
            QJsonObject f;
            f["t_min"] = round3(msSince(soak) / 60000.0);
            f["what"] = what;
            f["media"] = QFileInfo(path).fileName();
            f["a"] = static_cast<qint64>(a);
            f["b"] = static_cast<qint64>(b);
            faults.append(f);
        };
        const auto handleCount = []() -> long long {
#ifdef Q_OS_WIN
            DWORD n = 0;
            if (GetProcessHandleCount(GetCurrentProcess(), &n)) return static_cast<long long>(n);
#endif
            return -1;
        };
        const auto threadCount = []() -> long long {
#ifdef Q_OS_WIN
            const DWORD pid = GetCurrentProcessId();
            const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snap == INVALID_HANDLE_VALUE) return -1;
            THREADENTRY32 te;
            te.dwSize = sizeof(te);
            long long n = 0;
            if (Thread32First(snap, &te)) {
                do {
                    if (te.th32OwnerProcessID == pid) ++n;
                } while (Thread32Next(snap, &te));
            }
            CloseHandle(snap);
            return n;
#else
            return -1;
#endif
        };
        const auto takeSample = [&](const QString& label) {
            const ProcSample ps = sampleProcess();
            QJsonObject o;
            o["t_min"] = round3(msSince(soak) / 60000.0);
            o["at"] = label;
            o["working_set_mb"] = round3(ps.workingSetMb);
            o["private_mb"] = round3(ps.privateMb);
            o["vram_mb"] = round3(ps.vramMb);
            o["handles"] = static_cast<qint64>(handleCount());
            o["threads"] = static_cast<qint64>(threadCount());
            samples.append(o);
        };
        const auto stopAll = [&]() {
            if (playTimer_.isActive() || playStartPending()) togglePlayPause();
            if (waitUntil(settled, 8000.0) < 0.0) ++unsettled;
            pump(80.0);
        };
        const auto sweep = [&](QSlider* s, long long from, long long to, double ms) {
            QElapsedTimer sw;
            sw.start();
            for (;;) {
                const double t = msSince(sw) / ms;
                if (t >= 1.0) break;
                s->setValue(static_cast<int>(
                    from + std::llround(static_cast<double>(to - from) * t)));
                pump(4.0);
            }
            s->setValue(static_cast<int>(to));
        };

        takeSample(QStringLiteral("start"));
        while (msSince(soak) < budgetMs) {
            for (const QString& path : media) {
                if (msSince(soak) >= budgetMs) break;
                // Deliberately NOT stopped first on odd cycles: the previous
                // media may still be playing when this open arrives.
                ++opens;
                if (!openPath(path) || !currentMedia_.has_value()) {
                    ++openFailures;
                    fault(QStringLiteral("open failed"), path, 0, 0);
                    stopAll();
                    continue;
                }
                pump(250.0);
                resize(kPerfWinW, kPerfWinH);
                pump(250.0);
                const long long maxF = playback_.state().maxFrame;
                const bool canPlay = frameSource_ && frameSource_->canPlay() && maxF > 0;
                const double fps = nominalFps();
                const auto at = [&](double t01) {
                    return static_cast<long long>(
                        std::llround(std::clamp(t01, 0.0, 1.0) * static_cast<double>(maxF)));
                };
                QSlider* s = timelineSlider_;

                // 1. Play from the top, then click the timeline WHILE playing:
                //    the scrub must interrupt the run and the release resume it.
                if (canPlay) {
                    playbackFramesPresented_ = std::numeric_limits<long long>::min() / 2;
                    togglePlayPause();
                    ++plays;
                    if (waitUntil([&]() { return playbackFramesPresented_ >= 1; }, 10000.0) < 0.0) {
                        ++playNoFrame;
                        playbackFramesPresented_ = 0;
                        fault(QStringLiteral("play presented nothing"), path, 0, 0);
                    }
                    pump(1800.0);
                    if (static_cast<double>(maxF) / fps > 6.0 && playTimer_.isActive()) {
                        s->setValue(static_cast<int>(at(0.25)));
                        s->setSliderDown(true);
                        pump(60.0);
                        s->setSliderDown(false);
                        pump(1200.0);
                        ++resumeChecks;
                        if (!playTimer_.isActive() && !playStartPending()) {
                            ++resumeFailures;
                            fault(QStringLiteral("did not resume after a click during play"),
                                  path, playback_.state().currentFrame, at(0.25));
                        }
                    }
                    stopAll();
                }

                // 2. Six clicks, scattered. Each must land on its own frame.
                if (maxF >= 12) {
                    const double pos[] = {0.82, 0.11, 0.57, 0.33, 0.94, 0.05};
                    int localTimeouts = 0;
                    for (double p01 : pos) {
                        const Landing l = clickSeek(at(p01));
                        ++seeks;
                        if (l.latencyMs < 0.0) {
                            ++seekTimeouts;
                            fault(QStringLiteral("seek timed out"), path, l.target, l.shown);
                            if (++localTimeouts >= 2) break;
                        } else if (l.shown != l.target) {
                            ++seekMismatches;
                            fault(QStringLiteral("seek landed elsewhere"), path, l.target, l.shown);
                        }
                        pump(40.0);
                    }
                }

                // 3. Six steps out, six back.
                if (maxF >= 24) {
                    clickSeek(at(0.5));
                    pump(120.0);
                    const long long origin = playback_.state().currentFrame;
                    int localTimeouts = 0;
                    for (int i = 0; i < 12 && localTimeouts < 2; ++i) {
                        const int delta = i < 6 ? +1 : -1;
                        const long long expect = playback_.state().currentFrame + delta;
                        const long long paintsBefore = viewer_->perfStats().paintCount;
                        stepOneFrame(delta, "soak");
                        ++steps;
                        const double w = waitUntil([&]() {
                            return settled() && playback_.state().currentFrame == expect
                                && viewer_->perfStats().paintCount > paintsBefore;
                        }, 15000.0);
                        if (w < 0.0) {
                            ++stepTimeouts;
                            ++localTimeouts;
                            fault(QStringLiteral("step timed out"), path, expect, shownFrame());
                        } else if (shownFrame() != expect) {
                            ++stepMismatches;
                            fault(QStringLiteral("step showed another frame"), path, expect, shownFrame());
                        }
                        pump(30.0);
                    }
                    if (localTimeouts == 0 && playback_.state().currentFrame != origin) {
                        ++stepMismatches;
                        fault(QStringLiteral("steps did not return to origin"), path,
                              origin, playback_.state().currentFrame);
                    }
                }

                // 4. One drag, held under a single press, with two hard
                //    reversals. The release must land on the frame it let go on.
                if (maxF >= 48) {
                    const long long a = playback_.state().currentFrame;
                    const long long target = at(0.6);
                    s->setValue(static_cast<int>(a));
                    s->setSliderDown(true);
                    sweep(s, a, at(0.9), 350.0);
                    sweep(s, at(0.9), at(0.2), 350.0);
                    sweep(s, at(0.2), target, 250.0);
                    s->setSliderDown(false);
                    ++drags;
                    const double w = waitUntil([&]() {
                        return settled() && playback_.state().currentFrame == target;
                    }, 15000.0);
                    if (w < 0.0) {
                        ++dragTimeouts;
                        fault(QStringLiteral("drag release timed out"), path, target, shownFrame());
                    } else {
                        pump(60.0);
                        if (shownFrame() != target) {
                            ++dragMismatches;
                            fault(QStringLiteral("drag released on another frame"), path,
                                  target, shownFrame());
                        }
                    }
                }

                // 5. A shuttle each way.
                if (canPlay && static_cast<double>(maxF) / fps > 4.0) {
                    clickSeek(at(0.7));
                    startShuttle(-1, trace::core::ShuttleEntry::AtOneX);
                    pump(1200.0);
                    // L OUT OF THE REVERSE RUN, with no stop in between: J then
                    // L. This is ordinary 1x forward playback arriving while a
                    // shuttle run's timer is still ticking, and it is the one
                    // route into a play-start that begins with a timer running.
                    // It must come out as ordinary playback: a timer, sound
                    // where the file has it, and about a second and a half of
                    // media in a second and a half -- not the reverse run's
                    // stale timeline dropping frames to "catch up".
                    {
                        const long long turnFrame = playback_.state().currentFrame;
                        startShuttle(+1, trace::core::ShuttleEntry::AtOneX);
                        pump(1500.0);
                        ++revToFwdChecks;
                        const double adv = static_cast<double>(
                            playback_.state().currentFrame - turnFrame);
                        const double expectAdv = 1.5 * fps;
                        const bool soundOk = !audio_.hasAudio() || audio_.isPlaying();
                        const bool rateOk = adv > 0.35 * expectAdv && adv < 1.4 * expectAdv;
                        if (!playTimer_.isActive() || !soundOk || !rateOk) {
                            ++revToFwdFailures;
                            fault(!playTimer_.isActive()
                                      ? QStringLiteral("J then L: no run")
                                      : !soundOk ? QStringLiteral("J then L: playing with no sound")
                                                 : QStringLiteral("J then L: wrong rate (frames advanced / expected)"),
                                  path, static_cast<long long>(adv),
                                  static_cast<long long>(expectAdv));
                        }
                    }
                    stopAll();
                    startShuttle(+1, trace::core::ShuttleEntry::AtTwoX);
                    pump(900.0);
                    stopAll();
                    shuttles += 2;
                }

                // 6. On odd cycles, leave it PLAYING into the next open.
                if (canPlay && (cycles % 2) == 1) {
                    clickSeek(at(0.1));
                    togglePlayPause();
                    pump(600.0);
                } else {
                    stopAll();
                }
                takeSample(QFileInfo(path).fileName());
            }
            ++cycles;
        }
        stopAll();
        closeMedia();
        pump(1500.0);
        takeSample(QStringLiteral("closed"));

        // Quartile medians of private bytes over the whole run. The first
        // quartile is caches filling; a leak is the LATER quartiles climbing.
        QJsonObject o;
        {
            std::vector<double> priv;
            for (const auto& v : samples) priv.push_back(v.toObject().value("private_mb").toDouble());
            QJsonArray q;
            const size_t n = priv.size();
            for (int k = 0; k < 4 && n >= 8; ++k) {
                std::vector<double> part(priv.begin() + static_cast<long long>(n * k / 4),
                                         priv.begin() + static_cast<long long>(n * (k + 1) / 4));
                q.append(round3(percentile(part, 0.50)));
            }
            o["private_mb_quartile_medians"] = q;
            double mx = 0.0;
            for (double v : priv) mx = std::max(mx, v);
            o["private_mb_max"] = round3(mx);
        }
        o["minutes"] = round3(msSince(soak) / 60000.0);
        o["media_count"] = static_cast<qint64>(media.size());
        o["cycles"] = static_cast<qint64>(cycles);
        o["opens"] = static_cast<qint64>(opens);
        o["open_failures"] = static_cast<qint64>(openFailures);
        o["plays"] = static_cast<qint64>(plays);
        o["play_no_frame"] = static_cast<qint64>(playNoFrame);
        o["resume_checks"] = static_cast<qint64>(resumeChecks);
        o["resume_failures"] = static_cast<qint64>(resumeFailures);
        o["seeks"] = static_cast<qint64>(seeks);
        o["seek_timeouts"] = static_cast<qint64>(seekTimeouts);
        o["seek_mismatches"] = static_cast<qint64>(seekMismatches);
        o["steps"] = static_cast<qint64>(steps);
        o["step_timeouts"] = static_cast<qint64>(stepTimeouts);
        o["step_mismatches"] = static_cast<qint64>(stepMismatches);
        o["drags"] = static_cast<qint64>(drags);
        o["drag_timeouts"] = static_cast<qint64>(dragTimeouts);
        o["drag_mismatches"] = static_cast<qint64>(dragMismatches);
        o["shuttles"] = static_cast<qint64>(shuttles);
        o["rev_to_fwd_checks"] = static_cast<qint64>(revToFwdChecks);
        o["rev_to_fwd_failures"] = static_cast<qint64>(revToFwdFailures);
        o["unsettled"] = static_cast<qint64>(unsettled);
        o["faults"] = faults;
        o["samples"] = samples;
        root["soak"] = o;
        return finish(0);
    }

    QJsonObject legs;
    bool mediaDescribed = false;
    const auto describeMedia = [&]() {
        if (mediaDescribed) return;
        mediaDescribed = true;
        QJsonObject m;
        const auto kind = currentMedia_->kind;
        m["kind"] = kind == MediaKind::VideoFile ? QStringLiteral("video")
                  : kind == MediaKind::ImageSequence ? QStringLiteral("sequence")
                  : kind == MediaKind::StillImage ? QStringLiteral("still")
                  : QStringLiteral("other");
        m["frames"] = static_cast<qint64>(playback_.state().maxFrame + 1);
        m["fps"] = round3(nominalFps());
        if (currentMedia_.has_value() && currentMedia_->kind == MediaKind::VideoFile) {
            const auto& vm = videoDecoder_.metadata();
            m["fps_from_average"] = vm.fpsFromAverage;
            m["fps_container_base"] = round3(vm.fpsContainerBase);
        }
        if (isVideo()) {
            captureDecoderTelemetry();
            const auto& vm = videoDecoder_.metadata();
            m["codec"] = vm.codecName;
            m["pix_fmt"] = vm.pixelFormatName;
            m["width"] = vm.width;
            m["height"] = vm.height;
            m["intra_only"] = vm.intraOnly;
            m["thread_type"] = hudPerf_.threadTypeIsFrame ? QStringLiteral("frame")
                                                          : QStringLiteral("slice");
            m["thread_count"] = hudPerf_.threadCount;
            m["decode_path"] = hudPerf_.decodePath;
            m["has_audio"] = audio_.hasAudio();
        }
        m["renderer"] = viewer_->rendererName();
        const double dpr = devicePixelRatioF();
        m["win"] = QStringLiteral("%1x%2")
            .arg(static_cast<int>(std::lround(width() * dpr)))
            .arg(static_cast<int>(std::lround(height() * dpr)));
        const QSize d = viewer_->perfStats().lastDrawSize;
        m["display"] = QStringLiteral("%1x%2").arg(d.width()).arg(d.height());
        m["hud"] = viewState_.showHud ? QStringLiteral("shown") : QStringLiteral("hidden");
        root["media"] = m;
    };

    // ---- leg: open ---------------------------------------------------------
    // Three opens. The first is PROCESS-cold (codec tables, conversion
    // contexts, textures and shaders have never been touched); whether the
    // FILE is cold is the harness's business, since only it can evict the OS
    // cache, and it says which in the result it wraps this in.
    {
        QJsonArray opens;
        bool anyOk = false;
        const int n = wantLeg("open") ? 3 : 1;
        for (int i = 0; i < n; ++i) {
            const OpenInfo info = openFresh();
            if (!info.ok) break;
            anyOk = true;
            describeMedia();
            QJsonObject o;
            o["open_call_ms"] = round3(info.openCallMs);
            o["first_paint_ms"] = round3(info.firstPaintMs);
            if (isVideo()) {
                captureDecoderTelemetry();
                o["decoder_open_ms"] = round3(hudPerf_.openMs);
                o["first_frame_ms"] = round3(hudPerf_.firstFrameMs);
            }
            opens.append(o);
        }
        if (!anyOk) {
            root["error"] = QStringLiteral("the media did not open");
            return finish(6);
        }
        QJsonObject o;
        o["opens"] = opens;
        const ProcSample ps = sampleProcess();
        o["proc"] = procJson(ps, ps, 0.0);
        legs["open"] = o;
    }

    const bool playable = frameSource_ && frameSource_->canPlay()
        && playback_.state().maxFrame > 0;
    const long long maxFrame = playback_.state().maxFrame;
    const auto frameAt = [&](double t01) {
        return static_cast<long long>(
            std::llround(std::clamp(t01, 0.0, 1.0) * static_cast<double>(maxFrame)));
    };
    // How long a run can last before it would run off the media: a clip
    // shorter than the requested window is measured to its end, not past it.
    const auto runWindowMs = [&](long long framesAvailable) {
        const double clipMs = 1000.0 * static_cast<double>(framesAvailable) / nominalFps();
        return std::min(playSeconds * 1000.0, std::max(500.0, clipMs - 250.0));
    };

    // Starts a run through `start`, waits for its first present, lets it run,
    // snapshots it, stops it. One function so play, reverse and the two
    // transition legs are measured identically.
    const auto measureRun = [&](const std::function<void()>& start, double windowMs,
                                QJsonObject& o) {
        const long long startFrame = playback_.state().currentFrame;
        const ProcSample p0 = sampleProcess();
        // Negative until THIS run establishes its timeline. A start that
        // pre-rolls returns before the timeline exists, and the count the
        // previous leg's run left behind would otherwise satisfy "this run has
        // presented a frame" before it had.
        playbackFramesPresented_ = std::numeric_limits<long long>::min() / 2;
        const long long prerollsBefore = playStartPrerolls_;
        QElapsedTimer t;
        t.start();
        start();
        // Time spent inside the start call itself: audio priming and whatever
        // the request preparation does, all of it on the UI thread.
        o["start_call_ms"] = round3(msSince(t));
        // THE FIRST 600ms, SAMPLED. Every steady-state counter is an average
        // over the run; the start of a run is where a held or doubled frame
        // lives, and the only way to see WHY is the audio clock's own terms
        // beside the playhead, sample by sample. Polled from a timer rather
        // than recorded in the tick, so the tick pays nothing for it.
        QJsonArray trace;
        {
            long long lastPresented = -1;
            const double startS = audio_.isPlaying() ? audio_.stats().clockSeconds : 0.0;
            waitUntil([&]() {
                const double now = msSince(t);
                if (playbackFramesPresented_ != lastPresented) {
                    lastPresented = playbackFramesPresented_;
                    QJsonObject e;
                    e["t_ms"] = round3(now);
                    e["presented"] = static_cast<qint64>(playbackFramesPresented_);
                    e["frame"] = static_cast<qint64>(playback_.state().currentFrame);
                    e["audio_rep"] = static_cast<qint64>(audioRepeatedFrames_);
                    if (audio_.isPlaying()) {
                        const auto as = audio_.stats();
                        const double bps = as.deviceBufferMs > 0.0 && as.sinkBufferBytes > 0
                            ? static_cast<double>(as.sinkBufferBytes) / as.deviceBufferMs : 0.0;
                        e["processed_ms"] = round3(static_cast<double>(as.processedUSecs) / 1000.0);
                        e["inflight_ms"] = bps > 0.0
                            ? round3(static_cast<double>(as.sinkBufferBytes - as.sinkFreeBytes) / bps)
                            : -1.0;
                        e["smoothed_latency_ms"] = round3(as.smoothedLatencyMs);
                        e["clock_ms"] = round3((as.clockSeconds - startS) * 1000.0);
                        e["clock_ready"] = audio_.clockReady();
                    }
                    if (trace.size() < 24) trace.append(e);
                }
                return now >= 600.0;
            }, 700.0);
        }
        o["start_trace"] = trace;
        const double first = playbackFramesPresented_ >= 1 ? 0.0 : waitUntil(
            [&]() { return playbackFramesPresented_ >= 1; }, 10000.0);
        // From the trace when it caught the first present (it polls at 1ms).
        double firstMs = first >= 0.0 ? msSince(t) : -1.0;
        for (const auto& v : trace) {
            if (v.toObject().value("presented").toInteger() >= 1) {
                firstMs = v.toObject().value("t_ms").toDouble();
                break;
            }
        }
        o["first_present_ms"] = round3(firstMs);
        o["preroll"] = playStartPrerolls_ > prerollsBefore;
        o["preroll_ms"] = playStartPrerolls_ > prerollsBefore ? round3(playStartPrerollMs_) : 0.0;
        if (playbackFramesPresented_ < 0) playbackFramesPresented_ = 0;
        waitUntil([&]() { return !playTimer_.isActive(); },
                  std::max(0.0, windowMs - msSince(t)));
        const double wall = msSince(t);
        const ProcSample p1 = sampleProcess();
        const QJsonObject run = collectRun(startFrame, wall);
        for (auto it = run.begin(); it != run.end(); ++it) o[it.key()] = it.value();
        o["proc"] = procJson(p0, p1, wall);
        stopRun();
    };

    // ---- leg: play ---------------------------------------------------------
    if (wantLeg("play")) {
        QJsonObject o;
        if (!playable) {
            o["skipped"] = QStringLiteral("not playable");
        } else if (openFresh().ok) {
            measureRun([&]() { togglePlayPause(); }, runWindowMs(maxFrame), o);
        }
        legs["play"] = o;
    }

    // ---- leg: reverse ------------------------------------------------------
    if (wantLeg("reverse")) {
        QJsonObject o;
        if (!playable) {
            o["skipped"] = QStringLiteral("not playable");
        } else if (openFresh().ok) {
            // From as far in as the window needs, capped at the last frame --
            // positioned by a click, which jumps, rather than by a drag, which
            // would shuttle there and pre-fill the cache the run is about to
            // read (revplay.ps1's own reason).
            const long long want = static_cast<long long>(
                std::ceil((playSeconds + 0.5) * nominalFps()));
            const long long from = std::min(maxFrame, std::max<long long>(1, want));
            const Landing l = clickSeek(from);
            o["start_frame"] = static_cast<qint64>(from);
            o["position_latency_ms"] = round3(l.latencyMs);
            pump(250.0);
            measureRun([&]() { startShuttle(-1, trace::core::ShuttleEntry::AtOneX); },
                       runWindowMs(from), o);
        }
        legs["reverse"] = o;
    }

    // ---- leg: seek ---------------------------------------------------------
    // Twelve timeline clicks at fixed, scattered positions: the same targets
    // on every run, so two results are comparable seek for seek.
    if (wantLeg("seek")) {
        QJsonObject o;
        if (maxFrame < 2) {
            o["skipped"] = QStringLiteral("too short");
        } else if (openFresh().ok) {
            static const double kSpots[] = {0.73, 0.12, 0.55, 0.31, 0.92, 0.05,
                                            0.64, 0.41, 0.86, 0.23, 0.50, 0.99};
            std::vector<double> lat, call;
            QJsonArray each;
            long long mismatches = 0;
            long long timeouts = 0;
            const ProcSample p0 = sampleProcess();
            QElapsedTimer t;
            t.start();
            for (double spot : kSpots) {
                const Landing l = clickSeek(frameAt(spot));
                QJsonObject e;
                e["target"] = static_cast<qint64>(l.target);
                e["shown"] = static_cast<qint64>(l.shown);
                e["latency_ms"] = round3(l.latencyMs);
                e["ui_block_ms"] = round3(l.callMs);
                each.append(e);
                if (l.latencyMs < 0.0) ++timeouts;
                else lat.push_back(l.latencyMs);
                call.push_back(l.callMs);
                if (l.shown != l.target) ++mismatches;
                // Two timeouts means the landing condition cannot be met on
                // this file (an index the media has no frame for). Say so and
                // stop, rather than spending three minutes proving it twelve
                // times.
                if (timeouts >= 2) {
                    o["aborted"] = QStringLiteral("two landings timed out");
                    break;
                }
                pump(120.0);
            }
            o["latency_ms"] = distribution(lat);
            o["ui_block_ms"] = distribution(call);
            if (isVideo()) {
                captureDecoderTelemetry();
                o["seeks"] = static_cast<qint64>(hudPerf_.seekSamples);
                o["nonref_eligible"] = static_cast<qint64>(hudPerf_.walkNonRefEligible);
                o["nonref_skipped"] = static_cast<qint64>(hudPerf_.walkNonRefSkipped);
                o["nonref_skip"] = hudPerf_.walkSkipNonRefEnabled;
                o["overshoot_reseeks"] = static_cast<qint64>(hudPerf_.seekOvershootReseeks);
            }
            o["mismatches"] = static_cast<qint64>(mismatches);
            o["timeouts"] = static_cast<qint64>(timeouts);
            o["each"] = each;
            o["proc"] = procJson(p0, sampleProcess(), msSince(t));
        }
        legs["seek"] = o;
    }

    // ---- leg: step ---------------------------------------------------------
    if (wantLeg("step")) {
        QJsonObject o;
        if (maxFrame < 24) {
            o["skipped"] = QStringLiteral("too short");
        } else if (openFresh().ok) {
            clickSeek(frameAt(0.5));
            pump(200.0);
            const auto stepRun = [&](int delta, int count, std::vector<double>& lat,
                                     std::vector<double>& call, long long& mism,
                                     long long& timeouts) {
                for (int i = 0; i < count; ++i) {
                    const long long expect = playback_.state().currentFrame + delta;
                    const long long paintsBefore = viewer_->perfStats().paintCount;
                    QElapsedTimer t;
                    t.start();
                    stepOneFrame(delta, "perf");
                    call.push_back(msSince(t));
                    const double w = waitUntil([&]() {
                        return settled() && playback_.state().currentFrame == expect
                            && viewer_->perfStats().paintCount > paintsBefore;
                    }, 15000.0);
                    if (w < 0.0) ++timeouts;
                    else lat.push_back(msSince(t));
                    if (shownFrame() != expect) ++mism;
                    if (timeouts >= 2) return;
                    pump(80.0);
                }
            };
            std::vector<double> fLat, fCall, bLat, bCall;
            long long mism = 0;
            long long timeouts = 0;
            const long long origin = playback_.state().currentFrame;
            stepRun(+1, 12, fLat, fCall, mism, timeouts);
            if (timeouts < 2) stepRun(-1, 12, bLat, bCall, mism, timeouts);
            if (timeouts >= 2) o["aborted"] = QStringLiteral("two steps timed out");
            o["forward_latency_ms"] = distribution(fLat);
            o["forward_ui_block_ms"] = distribution(fCall);
            o["backward_latency_ms"] = distribution(bLat);
            o["backward_ui_block_ms"] = distribution(bCall);
            o["mismatches"] = static_cast<qint64>(mism);
            o["timeouts"] = static_cast<qint64>(timeouts);
            // +12 then -12 has to come back to where it started.
            o["returned_to_origin"] = playback_.state().currentFrame == origin;
        }
        legs["step"] = o;
    }

    // ---- leg: seekplay -----------------------------------------------------
    // Click somewhere, then press Play. The first tick decodes on the UI
    // thread from wherever the landing left the decoder.
    if (wantLeg("seekplay")) {
        QJsonObject o;
        if (!playable || maxFrame < 48) {
            o["skipped"] = QStringLiteral("not playable or too short");
        } else if (openFresh().ok) {
            const long long from = frameAt(0.37);
            const Landing l = clickSeek(from);
            o["start_frame"] = static_cast<qint64>(from);
            o["position_latency_ms"] = round3(l.latencyMs);
            pump(300.0);
            measureRun([&]() { togglePlayPause(); },
                       std::min(2500.0, runWindowMs(maxFrame - from)), o);
        }
        legs["seekplay"] = o;
    }

    // ---- leg: stepbackplay -------------------------------------------------
    // Click, step back three frames, then Play. The steps are served from the
    // frame cache where they can be, which moves the PLAYHEAD and not the
    // decoder -- so this is the play-start that finds the decoder somewhere
    // other than the frame on screen.
    if (wantLeg("stepbackplay")) {
        QJsonObject o;
        if (!playable || maxFrame < 48) {
            o["skipped"] = QStringLiteral("not playable or too short");
        } else if (openFresh().ok) {
            const long long from = frameAt(0.61);
            clickSeek(from);
            pump(200.0);
            for (int i = 0; i < 3; ++i) {
                const long long expect = playback_.state().currentFrame - 1;
                stepOneFrame(-1, "perf");
                waitUntil([&]() {
                    return settled() && playback_.state().currentFrame == expect;
                }, 15000.0);
                pump(80.0);
            }
            const long long at = playback_.state().currentFrame;
            o["start_frame"] = static_cast<qint64>(at);
            pump(200.0);
            measureRun([&]() { togglePlayPause(); },
                       std::min(2500.0, runWindowMs(maxFrame - at)), o);
        }
        legs["stepbackplay"] = o;
    }

    // ---- leg: scrubplay ----------------------------------------------------
    // Play, drag the timeline forward while it plays, release. The release has
    // to land the exact frame and then resume the run.
    if (wantLeg("scrubplay")) {
        QJsonObject o;
        if (!playable || maxFrame < 72) {
            o["skipped"] = QStringLiteral("not playable or too short");
        } else if (openFresh().ok) {
            togglePlayPause();
            pump(1000.0);
            QSlider* s = timelineSlider_;
            const long long from = playback_.state().currentFrame;
            const long long to = std::min(
                maxFrame - static_cast<long long>(std::ceil(3.0 * nominalFps())),
                from + std::max<long long>(24, maxFrame / 5));
            if (to <= from) {
                o["skipped"] = QStringLiteral("no room to drag");
                stopRun();
            } else {
                s->setValue(static_cast<int>(from));
                s->setSliderDown(true);
                QElapsedTimer sw;
                sw.start();
                for (;;) {
                    const double t = msSince(sw) / 400.0;
                    if (t >= 1.0) break;
                    s->setValue(static_cast<int>(
                        from + std::llround(static_cast<double>(to - from) * t)));
                    pump(4.0);
                }
                s->setValue(static_cast<int>(to));
                // Until the resume re-establishes the timeline this stays
                // negative, so "the run has presented a frame" cannot be
                // satisfied by the count the run BEFORE the drag left behind.
                playbackFramesPresented_ = std::numeric_limits<long long>::min() / 2;
                o["release_frame"] = static_cast<qint64>(to);
                const long long startFrame = to;
                const ProcSample p0 = sampleProcess();
                QElapsedTimer t;
                t.start();
                s->setSliderDown(false);
                o["start_call_ms"] = round3(msSince(t));
                const double first = waitUntil(
                    [&]() { return playbackFramesPresented_ >= 1; }, 10000.0);
                o["first_present_ms"] = first >= 0.0 ? round3(msSince(t)) : -1.0;
                o["resumed"] = first >= 0.0 && playTimer_.isActive();
                if (first >= 0.0) {
                    waitUntil([&]() { return !playTimer_.isActive(); }, 2000.0);
                } else {
                    playbackFramesPresented_ = 0;
                }
                const double wall = msSince(t);
                const QJsonObject run = collectRun(startFrame, wall);
                for (auto it = run.begin(); it != run.end(); ++it) o[it.key()] = it.value();
                o["release_latency_ms"] = round3(scrubReleaseLatencyMs_);
                o["proc"] = procJson(p0, sampleProcess(), wall);
                stopRun();
            }
        }
        legs["scrubplay"] = o;
    }

    root["legs"] = legs;
    return finish(0);
}

} // namespace trace::app
