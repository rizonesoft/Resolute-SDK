#include <resolute/animation.h>

namespace rui {

std::atomic<AnimationManager::ReducedMotionQueryFn> AnimationManager::s_reducedMotionHook{nullptr};

void AnimationManager::SetReducedMotionQueryHook(ReducedMotionQueryFn hook) {
    s_reducedMotionHook.store(hook, std::memory_order_release);
}

bool AnimationManager::IsReducedMotion() {
    if (auto fn = s_reducedMotionHook.load(std::memory_order_acquire)) {
        return fn();
    }
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return !enabled;
    }
    return false;
}

void AnimationManager::StepForTest(float dtMs) {
    if (!EnsureUiThread(false)) return;
    if (m_ticking || m_animations.empty()) return;
    TickAll(dtMs);
}

// ── Singleton ───────────────────────────────────────────────
AnimationManager& AnimationManager::Instance() {
    static AnimationManager instance;
    return instance;
}

// ── UI-Thread Affinity (Audit #10) ──────────────────────────
bool AnimationManager::EnsureUiThread(bool bindIfUnset) {
    const DWORD tid = GetCurrentThreadId();
    DWORD expected = m_uiThreadId.load(std::memory_order_acquire);
    if (expected == 0) {
        if (!bindIfUnset) return false;
        if (m_uiThreadId.compare_exchange_strong(expected, tid, std::memory_order_acq_rel)) {
            return true;
        }
    }
    if (expected == tid) return true;
    m_wrongThreadRejects.fetch_add(1, std::memory_order_relaxed);
    return false;
}

DWORD AnimationManager::UiThreadId() const {
    return m_uiThreadId.load(std::memory_order_acquire);
}

uint64_t AnimationManager::WrongThreadRejectCount() const {
    return m_wrongThreadRejects.load(std::memory_order_relaxed);
}

void AnimationManager::ResetWrongThreadRejectCount() {
    m_wrongThreadRejects.store(0, std::memory_order_relaxed);
}

int AnimationManager::ComputeCountOnUiThread() const {
    if (!m_ticking) {
        return static_cast<int>(m_animations.size());
    }
    int count = 0;
    if (m_activeKept) {
        for (const auto& a : *m_activeKept) {
            if (!Dropped(a)) ++count;
        }
    }
    if (m_activeTicking) {
        const size_t n = m_activeTicking->size();
        if (!m_activeInComplete && m_activeIndex < n) {
            const auto& cur = (*m_activeTicking)[m_activeIndex];
            if (!cur.finished && !Dropped(cur)) ++count;
        }
        for (size_t j = m_activeIndex + 1u; j < n; ++j) {
            if (!Dropped((*m_activeTicking)[j])) ++count;
        }
    }
    // Newly queued animations in m_animations were added after any CancelAll()
    // and unconditionally survive into the next frame.
    count += static_cast<int>(m_animations.size());
    return count;
}

void AnimationManager::SyncLiveCount() {
    m_liveCount.store(ComputeCountOnUiThread(), std::memory_order_release);
}

// ── Timer ───────────────────────────────────────────────────
void AnimationManager::Start(HWND hostWindow) {
    if (hostWindow && IsWindow(hostWindow)) {
        const DWORD hostTid = GetWindowThreadProcessId(hostWindow, nullptr);
        if (hostTid != 0 && hostTid != GetCurrentThreadId()) {
            m_wrongThreadRejects.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    if (!EnsureUiThread(true)) return;
    if (m_running) return;
    m_hostWindow = hostWindow;
    m_lastTick   = GetTickCount();
    m_timerId    = SetTimer(hostWindow, 0xEA01, kFrameInterval, TimerCallback);
    m_running    = (m_timerId != 0);
}

void AnimationManager::Stop() {
    if (!EnsureUiThread(false)) return;
    if (m_running) {
        KillTimer(m_hostWindow, m_timerId);
        m_timerId = 0;
        m_running = false;
    }
    m_animations.clear();
    if (m_ticking) {
        m_cancelAll = true;
        m_releaseUiThreadAfterTick = true;
    } else {
        SyncLiveCount();
        m_uiThreadId.store(0, std::memory_order_release);
    }
}

void CALLBACK AnimationManager::TimerCallback(HWND, UINT, UINT_PTR, DWORD) {
    Instance().OnTick();
}

void AnimationManager::OnTick() {
    if (!EnsureUiThread(false)) return;
    // A callback that pumps a nested message loop can dispatch another
    // timer tick; it is skipped, so it cannot clear this frame's
    // cancellations mid-frame (panel round 1 of the D00 T02 §7 review).
    if (m_ticking) return;
    if (m_animations.empty()) return;

    DWORD now = GetTickCount();
    float dt  = static_cast<float>(now - m_lastTick);
    m_lastTick = now;

    // Clamp deltatime to avoid huge jumps (e.g., after sleep/breakpoint)
    if (dt > 100.0f) dt = 16.0f;
    TickAll(dt);
}

void AnimationManager::TickAll(float dt) {
    // Tick a moved-out copy: animations added by callbacks land in
    // m_animations and join after the frame; cancellations are recorded
    // and skip every later callback of the frame.
    std::vector<Animation> ticking;
    ticking.swap(m_animations);
    std::vector<Animation> kept;
    kept.reserve(ticking.size());

    m_activeTicking    = &ticking;
    m_activeKept       = &kept;
    m_activeIndex      = 0;
    m_activeInComplete = false;
    m_ticking          = true;
    m_cancelAll        = false;
    m_cancelledIds.clear();
    m_deadOwners.clear();

    struct TickScopeGuard {
        AnimationManager* self;
        bool active = true;
        ~TickScopeGuard() {
            if (active) {
                self->m_ticking          = false;
                self->m_activeTicking    = nullptr;
                self->m_activeKept       = nullptr;
                self->m_activeIndex      = 0;
                self->m_activeInComplete = false;
                self->m_cancelledIds.clear();
                self->m_deadOwners.clear();
                self->m_cancelAll        = false;
                self->SyncLiveCount();
                if (self->m_releaseUiThreadAfterTick) {
                    self->m_releaseUiThreadAfterTick = false;
                    self->m_uiThreadId.store(0, std::memory_order_release);
                }
            }
        }
    } tickGuard{this};

    for (size_t i = 0; i < ticking.size(); ++i) {
        m_activeIndex      = i;
        m_activeInComplete = false;
        auto& anim         = ticking[i];
        if (Dropped(anim)) continue;
        if (anim.Step(dt)) {
            if (anim.onUpdate) anim.onUpdate(anim.current, anim);
            // The update may have torn its own owner down: its completion
            // must not run against it (independent review of D00 T02 §7).
            if (Dropped(anim)) continue;
            if (anim.finished) {
                m_activeInComplete = true;
                if (anim.onComplete) anim.onComplete();
                continue;
            }
        }
        kept.push_back(std::move(anim));
    }
    tickGuard.active   = false;
    m_ticking          = false;
    m_activeTicking    = nullptr;
    m_activeKept       = nullptr;
    m_activeIndex      = 0;
    m_activeInComplete = false;

    // A callback later in the frame may have cancelled an animation that
    // already ticked and was kept: filter against the frame's final
    // cancellations before they are cleared (independent review).
    kept.erase(std::remove_if(kept.begin(), kept.end(),
                              [this](const Animation& a) { return Dropped(a); }),
               kept.end());
    for (auto& added : m_animations) kept.push_back(std::move(added));
    m_animations.swap(kept);
    m_cancelledIds.clear();
    m_deadOwners.clear();
    m_cancelAll = false;
    SyncLiveCount();
    if (m_releaseUiThreadAfterTick) {
        m_releaseUiThreadAfterTick = false;
        m_uiThreadId.store(0, std::memory_order_release);
    }
}

bool AnimationManager::Dropped(const Animation& a) const {
    if (m_cancelAll) return true;
    if (std::find(m_cancelledIds.begin(), m_cancelledIds.end(), a.id) != m_cancelledIds.end()) return true;
    return a.owner && std::find(m_deadOwners.begin(), m_deadOwners.end(), a.owner) != m_deadOwners.end();
}

// ── Add / Animate ───────────────────────────────────────────
uint32_t AnimationManager::Add(Animation anim) {
    if (!EnsureUiThread(true)) return 0;
    if (!anim.easing) anim.easing = ease::Linear;
    if (anim.delay < 0.0f) anim.delay = 0.0f;
    const uint32_t id = m_nextId++;
    anim.id      = id;
    anim.current = anim.from;

    if (IsReducedMotion()) {
        anim.duration = 0.0f;
        anim.delay    = 0.0f;
        anim.Step(0.0f);

        const uint64_t startCancelSeq  = m_cancelAllSeq;
        const size_t   startCancelled  = m_cancelledIds.size();
        const size_t   startDeadOwners = m_deadOwners.size();
        ++m_immediateDepth;
        struct ImmediateGuard {
            AnimationManager* self;
            ~ImmediateGuard() {
                --self->m_immediateDepth;
                if (self->m_immediateDepth == 0 && !self->m_ticking) {
                    self->m_cancelledIds.clear();
                    self->m_deadOwners.clear();
                    self->m_cancelAll = false;
                }
                self->SyncLiveCount();
            }
        } guard{this};

        if (anim.onUpdate) {
            anim.onUpdate(anim.current, anim);
        }
        bool dropped = (m_cancelAllSeq != startCancelSeq);
        if (!dropped) {
            for (size_t i = startCancelled; i < m_cancelledIds.size(); ++i) {
                if (m_cancelledIds[i] == id) {
                    dropped = true;
                    break;
                }
            }
        }
        if (!dropped && anim.owner) {
            for (size_t i = startDeadOwners; i < m_deadOwners.size(); ++i) {
                if (m_deadOwners[i] == anim.owner) {
                    dropped = true;
                    break;
                }
            }
        }
        if (!dropped && anim.onComplete) {
            anim.onComplete();
        }
        return id;
    }

    m_animations.push_back(std::move(anim));
    SyncLiveCount();
    return id;
}

uint32_t AnimationManager::Animate(
    float from, float to, float durationMs,
    EaseFn easing,
    std::function<void(float, const Animation&)> onUpdate,
    std::function<void()> onComplete,
    float delayMs)
{
    return AnimateFor(nullptr, from, to, durationMs, easing, std::move(onUpdate), std::move(onComplete), delayMs);
}

uint32_t AnimationManager::AnimateFor(
    const void* owner,
    float from, float to, float durationMs,
    EaseFn easing,
    std::function<void(float, const Animation&)> onUpdate,
    std::function<void()> onComplete,
    float delayMs)
{
    Animation a;
    a.owner      = owner;
    a.from       = from;
    a.to         = to;
    a.current    = from;
    a.duration   = durationMs;
    a.delay      = delayMs;
    a.easing     = easing;
    a.onUpdate   = std::move(onUpdate);
    a.onComplete = std::move(onComplete);
    return Add(std::move(a));
}

void AnimationManager::AnimateStaggered(
    int count, float from, float to,
    float durationMs, float staggerMs,
    EaseFn easing,
    const std::function<void(int index, float value)>& onUpdate,
    const std::function<void()>& onAllComplete)
{
    AnimateStaggeredFor(nullptr, count, from, to, durationMs, staggerMs, easing, onUpdate, onAllComplete);
}

void AnimationManager::AnimateStaggeredFor(
    const void* owner,
    int count, float from, float to,
    float durationMs, float staggerMs,
    EaseFn easing,
    const std::function<void(int index, float value)>& onUpdate,
    const std::function<void()>& onAllComplete)
{
    if (count <= 0) return;
    if (!EnsureUiThread(true)) return;

    if (IsReducedMotion()) {
        // Scope cancellation across the entire reduced-motion batch so owner
        // teardown in an early item stops all remaining items and onAllComplete.
        const uint64_t startCancelSeq  = m_cancelAllSeq;
        const size_t   startDeadOwners = m_deadOwners.size();
        ++m_immediateDepth;
        struct BatchGuard {
            AnimationManager* self;
            ~BatchGuard() {
                --self->m_immediateDepth;
                if (self->m_immediateDepth == 0 && !self->m_ticking) {
                    self->m_cancelledIds.clear();
                    self->m_deadOwners.clear();
                    self->m_cancelAll = false;
                }
                self->SyncLiveCount();
            }
        } batchGuard{this};

        auto isBatchCancelled = [&]() -> bool {
            if (m_cancelAllSeq != startCancelSeq) return true;
            if (owner) {
                for (size_t k = startDeadOwners; k < m_deadOwners.size(); ++k) {
                    if (m_deadOwners[k] == owner) return true;
                }
            }
            return false;
        };

        auto completed = std::make_shared<int>(0);
        for (int i = 0; i < count; ++i) {
            if (isBatchCancelled()) return;
            auto updateFn = [i, onUpdate](float val, const Animation&) {
                if (onUpdate) onUpdate(i, val);
            };
            auto completeFn = [completed, count, onAllComplete]() {
                (*completed)++;
                if (*completed >= count && onAllComplete) {
                    onAllComplete();
                }
            };
            AnimateFor(owner, from, to, 0.0f, easing,
                       std::move(updateFn), std::move(completeFn), 0.0f);
        }
        return;
    }

    auto completed = std::make_shared<int>(0);

    for (int i = 0; i < count; i++) {
        float delay = static_cast<float>(i) * staggerMs;

        // Capture index by value
        auto updateFn = [i, onUpdate](float val, const Animation&) {
            if (onUpdate) onUpdate(i, val);
        };

        auto completeFn = [completed, count, onAllComplete]() {
            (*completed)++;
            if (*completed >= count && onAllComplete) {
                onAllComplete();
            }
        };

        AnimateFor(owner, from, to, durationMs, easing,
                   std::move(updateFn), std::move(completeFn), delay);
    }
}

// ── Cancel ──────────────────────────────────────────────────
void AnimationManager::Cancel(uint32_t id) {
    if (!EnsureUiThread(false)) return;
    if (m_ticking || m_immediateDepth > 0) m_cancelledIds.push_back(id);
    m_animations.erase(
        std::remove_if(m_animations.begin(), m_animations.end(),
            [id](const Animation& a) { return a.id == id; }),
        m_animations.end()
    );
    SyncLiveCount();
}

void AnimationManager::CancelAll() {
    if (!EnsureUiThread(false)) return;
    ++m_cancelAllSeq;
    if (m_ticking || m_immediateDepth > 0) m_cancelAll = true;
    m_animations.clear();
    SyncLiveCount();
}

void AnimationManager::CancelOwner(const void* owner) {
    if (!owner) return;
    if (!EnsureUiThread(false)) return;
    if (m_ticking || m_immediateDepth > 0) m_deadOwners.push_back(owner);
    m_animations.erase(
        std::remove_if(m_animations.begin(), m_animations.end(),
            [owner](const Animation& a) { return a.owner == owner; }),
        m_animations.end()
    );
    SyncLiveCount();
}

int AnimationManager::Flush(int maxPasses) {
    if (!EnsureUiThread(false)) return Count();
    if (m_ticking) return Count();
    for (int pass = 0; pass < maxPasses && !m_animations.empty(); ++pass)
        TickAll(1.0e9f);  // longer than any duration and delay
    return Count();
}

// ── Queries ─────────────────────────────────────────────────
bool AnimationManager::IsAnimating() const {
    return Count() > 0;
}

int AnimationManager::Count() const {
    const DWORD uiTid = m_uiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && uiTid == GetCurrentThreadId()) {
        return ComputeCountOnUiThread();
    }
    return m_liveCount.load(std::memory_order_acquire);
}

} // namespace rui
