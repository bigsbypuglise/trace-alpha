#include "core/SequenceReadAhead.h"

#include <algorithm>
#include <chrono>

namespace trace::core {

SequenceReadAhead::SequenceReadAhead() = default;

SequenceReadAhead::~SequenceReadAhead() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        ++epoch_;
        queue_.clear();
        queuedSet_.clear();
    }
    workCv_.notify_all();
    doneCv_.notify_all();
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
}

void SequenceReadAhead::configure(int workers, long long budgetBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    workerCount_ = std::clamp(workers, 1, 16);
    budgetBytes_ = std::max<long long>(budgetBytes, 16LL * 1024 * 1024);
}

void SequenceReadAhead::dropHeldLocked() {
    counters_.evicted += static_cast<long long>(ready_.size());
    ready_.clear();
    readyBytes_ = 0;
    queue_.clear();
    queuedSet_.clear();
    failedSet_.clear();
    // Reads still running belong to the epoch that just ended. They are
    // forgotten HERE rather than when they finish: left in the set, a frame of
    // the new source with the same index would be refused a read of its own
    // until the stale one happened to complete.
    inFlight_.clear();
    urgentFrame_ = -1;
    keepLo_ = 0;
    keepHi_ = -1;
}

void SequenceReadAhead::setSource(const QStringList& framePaths, const QString& preferredPass) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++epoch_;
        paths_ = framePaths;
        preferredPass_ = preferredPass;
        frameBytes_ = 0;
        dropHeldLocked();
    }
    // A waiter on the old source must not sleep out its timeout.
    doneCv_.notify_all();
}

void SequenceReadAhead::setPreferredPass(const QString& preferredPass) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (preferredPass == preferredPass_) return;
        ++epoch_;
        preferredPass_ = preferredPass;
        // A different pass is a different channel span and may be a different
        // size (a data pass is not always the size of a colour one in bytes
        // once alpha is counted), so the depth estimate starts again too.
        frameBytes_ = 0;
        dropHeldLocked();
    }
    doneCv_.notify_all();
}

bool SequenceReadAhead::hasSource() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return paths_.size() > 1;
}

void SequenceReadAhead::ensureWorkersLocked() {
    while (static_cast<int>(threads_.size()) < workerCount_) {
        threads_.emplace_back([this]() { workerMain(); });
    }
}

// May a worker start another read? Always for the frame the UI thread is
// blocked on -- refusing that one for the sake of the budget would turn a
// memory bound into a stall. Otherwise only while what is held plus what is
// being read stays inside the budget.
bool SequenceReadAhead::runnableLocked() const {
    if (queue_.empty()) return false;
    if (urgentFrame_ >= 0 && queuedSet_.count(urgentFrame_)) return true;
    const long long perFrame = std::max<long long>(frameBytes_, 1);
    const long long committed =
        readyBytes_ + static_cast<long long>(inFlight_.size()) * perFrame;
    // One read is always allowed: before the first frame has been measured
    // there is no size to budget with, and a budget smaller than one frame must
    // degrade to "one at a time", not to "never".
    if (inFlight_.empty() && ready_.empty()) return true;
    return committed + perFrame <= budgetBytes_;
}

void SequenceReadAhead::want(const std::vector<long long>& frames, long long keepLo,
                             long long keepHi) {
    bool wake = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (paths_.size() <= 1) return;
        keepLo_ = keepLo;
        keepHi_ = keepHi;

        // Held results the caller has moved away from are released first, so
        // the budget they occupy is available to the frames named below.
        for (auto it = ready_.begin(); it != ready_.end();) {
            if (it->first < keepLo || it->first > keepHi) {
                readyBytes_ -= it->second.frame.buffer
                    ? it->second.frame.buffer->sizeInBytes() : 0;
                ++counters_.evicted;
                it = ready_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = failedSet_.begin(); it != failedSet_.end();) {
            if (*it < keepLo || *it > keepHi) it = failedSet_.erase(it);
            else ++it;
        }

        // The queue is REPLACED, in the caller's order: a frame queued by an
        // earlier call and not named now is one the playhead has moved past.
        queue_.clear();
        queuedSet_.clear();
        const long long count = static_cast<long long>(paths_.size());
        for (long long f : frames) {
            if (f < 0 || f >= count) continue;
            if (ready_.count(f) || inFlight_.count(f) || failedSet_.count(f)) continue;
            if (!queuedSet_.insert(f).second) continue;
            queue_.push_back(f);
            ++counters_.requested;
        }
        if (!queue_.empty()) {
            ensureWorkersLocked();
            wake = true;
        }
    }
    if (wake) workCv_.notify_all();
}

std::optional<CachedFrame> SequenceReadAhead::take(long long frame, int timeoutMs) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto ready = ready_.find(frame);
    if (ready == ready_.end()) {
        const bool pending = queuedSet_.count(frame) || inFlight_.count(frame);
        if (!pending) return std::nullopt;

        // Asked for, not here yet. It becomes the urgent frame either way, so
        // a read that finishes after the keep window has moved is still kept
        // for the caller that is blocked on it. If it is still only QUEUED it
        // also goes to the front and is exempted from the budget -- the UI
        // thread is about to block on it, and nothing else matters more.
        urgentFrame_ = frame;
        if (queuedSet_.count(frame)) {
            ++counters_.urgent;
            auto pos = std::find(queue_.begin(), queue_.end(), frame);
            if (pos != queue_.end() && pos != queue_.begin()) {
                queue_.erase(pos);
                queue_.push_front(frame);
            }
            lock.unlock();
            workCv_.notify_all();
            lock.lock();
        }

        const long long epoch = epoch_;
        const auto t0 = std::chrono::steady_clock::now();
        doneCv_.wait_for(lock, std::chrono::milliseconds(std::max(timeoutMs, 0)), [&]() {
            return stop_ || epoch_ != epoch || ready_.count(frame) || failedSet_.count(frame)
                || (!queuedSet_.count(frame) && !inFlight_.count(frame));
        });
        const double waitedMs = std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - t0).count();
        ++counters_.waited;
        counters_.waitMsTotal += waitedMs;
        counters_.waitMsMax = std::max(counters_.waitMsMax, waitedMs);
        if (urgentFrame_ == frame) urgentFrame_ = -1;
        if (epoch_ != epoch) return std::nullopt;
        ready = ready_.find(frame);
        if (ready == ready_.end()) return std::nullopt;
    }

    CachedFrame out = ready->second;
    readyBytes_ -= out.frame.buffer ? out.frame.buffer->sizeInBytes() : 0;
    ready_.erase(ready);
    ++counters_.taken;
    lock.unlock();
    // Room was just made: a worker parked on the budget can go again.
    workCv_.notify_one();
    return out;
}

int SequenceReadAhead::affordableDepth(int maxDepth) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (frameBytes_ <= 0) return 1;
    const long long n = budgetBytes_ / frameBytes_;
    return static_cast<int>(std::clamp<long long>(n, 1, std::max(maxDepth, 1)));
}

SequenceReadAhead::Stats SequenceReadAhead::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats s = counters_;
    s.readyBytes = readyBytes_;
    s.readyCount = static_cast<int>(ready_.size());
    s.inFlight = static_cast<int>(inFlight_.size());
    s.queued = static_cast<int>(queue_.size());
    s.workers = static_cast<int>(threads_.size());
    s.frameBytes = frameBytes_;
    s.budgetBytes = budgetBytes_;
    return s;
}

void SequenceReadAhead::resetCounters() {
    std::lock_guard<std::mutex> lock(mutex_);
    counters_ = Stats{};
}

void SequenceReadAhead::workerMain() {
    // This worker's own loader. Its duplicate-pass cache is keyed on the
    // channel names, so it is filled by this worker's first read of a sequence
    // and reused for every frame after it.
    StillImageLoader loader;
    QString loaderPass;
    bool loaderPassSet = false;

    for (;;) {
        long long frame = -1;
        long long epoch = 0;
        QString path;
        QString pass;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            workCv_.wait(lock, [this]() { return stop_ || runnableLocked(); });
            if (stop_) return;

            if (urgentFrame_ >= 0 && queuedSet_.count(urgentFrame_)) {
                frame = urgentFrame_;
                auto pos = std::find(queue_.begin(), queue_.end(), frame);
                if (pos != queue_.end()) queue_.erase(pos);
            } else {
                frame = queue_.front();
                queue_.pop_front();
            }
            queuedSet_.erase(frame);
            if (frame < 0 || frame >= static_cast<long long>(paths_.size())) continue;
            inFlight_.insert(frame);
            epoch = epoch_;
            path = paths_.at(static_cast<int>(frame));
            pass = preferredPass_;
        }

        if (!loaderPassSet || loaderPass != pass) {
            loader.setPreferredPass(pass);
            loaderPass = pass;
            loaderPassSet = true;
        }

        const auto t0 = std::chrono::steady_clock::now();
        LoadedImageInfo info;
        QString error;
        const bool ok = loader.load(path, info, error) && info.buffer;
        const double loadMs = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0).count();

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (epoch != epoch_) {
                // The source or the pass changed while this was being read. The
                // epoch change already emptied the in-flight set, and an entry
                // with this index now would belong to the NEW source -- so it
                // is deliberately not touched here.
                ++counters_.droppedStale;
            } else {
                inFlight_.erase(frame);
                if (!ok) {
                    failedSet_.insert(frame);
                    ++counters_.failed;
                } else {
                    const long long bytes = info.buffer->sizeInBytes();
                    frameBytes_ = bytes;
                    counters_.loadMsMax = std::max(counters_.loadMsMax, loadMs);
                    counters_.loadMsAvg = counters_.loadMsAvg <= 0.0
                        ? loadMs
                        : counters_.loadMsAvg + (loadMs - counters_.loadMsAvg) * 0.1;
                    const bool wanted = (frame >= keepLo_ && frame <= keepHi_)
                                        || frame == urgentFrame_;
                    if (wanted) {
                        CachedFrame cf;
                        cf.frameIndex = frame;
                        cf.path = info.filePath;
                        cf.frame.buffer = info.buffer;
                        cf.frame.frameIndex = frame;
                        cf.width = info.width;
                        cf.height = info.height;
                        cf.channels = info.channels;
                        ready_[frame] = std::move(cf);
                        readyBytes_ += bytes;
                        ++counters_.completed;
                    } else {
                        ++counters_.droppedUnwanted;
                    }
                }
            }
        }
        doneCv_.notify_all();
        // A finished read may have freed budget for the next one (an unwanted
        // result holds nothing) -- and the other workers are parked on the same
        // condition.
        workCv_.notify_all();
    }
}

} // namespace trace::core
