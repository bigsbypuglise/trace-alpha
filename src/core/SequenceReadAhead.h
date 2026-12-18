#pragma once

#include <QString>
#include <QStringList>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/FrameCache.h"
#include "core/StillImageLoader.h"

namespace trace::core {

// IMAGE-SEQUENCE FRAMES, READ OFF THE UI THREAD.
//
// Why this exists, in one number: a full load of one frame of the 27-channel
// DWAA sequence measures ~42.5ms, synchronous on the UI thread, against a
// 41.67ms frame budget at 24fps (docs/exr-dwaa-stage-decomposition.md). The
// stride-aware prefetch already runs at ~1.02 loads per presented frame, so no
// scheduling change can reach real time: the read IS the budget. The only lever
// left is where the read runs.
//
// WHAT IT IS: a small pool of workers, each with its OWN StillImageLoader, that
// load the frames the caller says it will want next and hold the results until
// they are asked for. It is a lookahead CACHE and never a schedule -- the tick
// still decides which frame is presented and when, exactly as it did; this only
// changes whether that frame's pixels are already in memory when it asks.
//
// WHAT MAKES IT SAFE:
//
//   * One loader per worker. StillImageLoader caches its duplicate-pass
//     measurement in mutable members, so sharing one across threads would race;
//     a loader of its own costs each worker that measurement once.
//   * Results are keyed by frame index AND an epoch. Changing the source or the
//     active EXR pass bumps the epoch, and a read that finishes under an old one
//     is dropped -- the same latest-wins rule requestGeneration_ enforces for
//     video. A frame index alone would let a read of the PREVIOUS pass be
//     presented as the new one.
//   * Bounded by BYTES, not by count. A float 1080p frame is 33MB and a float 4K
//     one is 133MB; a count that is comfortable at one is 800MB at the other.
//     Workers do not start a new read while the results held plus the reads in
//     flight would pass the budget.
//   * A read cannot be cancelled once started (it is one OpenImageIO call), so
//     nothing here pretends to: a superseded read runs to completion and its
//     result is dropped. Destruction waits for at most one read per worker.
//
// It never touches a decoder, a renderer or any Qt object with thread affinity:
// the result is a refcounted FrameBuffer plus plain fields.
class SequenceReadAhead {
public:
    struct Stats {
        long long requested = 0;       // frames ever queued
        long long completed = 0;       // reads that finished and were kept
        long long taken = 0;           // results handed to the caller
        long long waited = 0;          // takes that had to block for a read in flight
        double waitMsTotal = 0.0;
        double waitMsMax = 0.0;
        long long droppedStale = 0;    // finished under an old epoch
        long long droppedUnwanted = 0; // finished after the caller stopped wanting it
        long long evicted = 0;         // held, then discarded unread
        long long failed = 0;
        long long urgent = 0;          // waits that had to promote a queued frame
        long long readyBytes = 0;
        int readyCount = 0;
        int inFlight = 0;
        int queued = 0;
        int workers = 0;
        double loadMsAvg = 0.0;        // per read, measured on the worker
        double loadMsMax = 0.0;
        long long frameBytes = 0;      // size of the last frame read
        long long budgetBytes = 0;
    };

    SequenceReadAhead();
    ~SequenceReadAhead();

    SequenceReadAhead(const SequenceReadAhead&) = delete;
    SequenceReadAhead& operator=(const SequenceReadAhead&) = delete;

    // Worker count and byte budget. Takes effect for workers not yet started;
    // call before the first want().
    void configure(int workers, long long budgetBytes);

    // A new sequence (or none: an empty list). Drops everything held or queued
    // and makes every read in flight stale.
    void setSource(const QStringList& framePaths, const QString& preferredPass);

    // The active EXR pass changed: every frame is now a different picture.
    void setPreferredPass(const QString& preferredPass);

    // The frames the caller expects to present next, most wanted first, and the
    // index window [keepLo, keepHi] outside which a held result is no longer
    // useful. Queued frames not named here are dropped (latest wins); frames
    // already held, queued or being read are left alone.
    void want(const std::vector<long long>& frames, long long keepLo, long long keepHi);

    // The frame, if it is held or can be had by waiting for a read that has
    // already been asked for. Returns nullopt at once when the frame was never
    // requested or its read failed -- the caller loads it itself and reports
    // the error the ordinary way. Blocks for at most timeoutMs otherwise.
    std::optional<CachedFrame> take(long long frame, int timeoutMs);

    // Depth the byte budget allows, given the size of the frames being read.
    // 1 before any frame has been read.
    int affordableDepth(int maxDepth) const;

    bool hasSource() const;
    Stats stats() const;
    void resetCounters();

private:
    void ensureWorkersLocked();
    void workerMain();
    bool runnableLocked() const;
    void dropHeldLocked();

    mutable std::mutex mutex_;
    std::condition_variable workCv_;
    std::condition_variable doneCv_;
    std::vector<std::thread> threads_;
    bool stop_ = false;

    int workerCount_ = 3;
    long long budgetBytes_ = 512LL * 1024 * 1024;

    QStringList paths_;
    QString preferredPass_;
    long long epoch_ = 0;

    std::deque<long long> queue_;
    std::unordered_set<long long> queuedSet_;
    std::unordered_set<long long> inFlight_;
    std::unordered_set<long long> failedSet_;
    std::unordered_map<long long, CachedFrame> ready_;
    long long readyBytes_ = 0;
    long long keepLo_ = 0;
    long long keepHi_ = -1;
    long long urgentFrame_ = -1;
    long long frameBytes_ = 0;

    Stats counters_;
};

} // namespace trace::core
