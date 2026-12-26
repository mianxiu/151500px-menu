#pragma once
#include <atomic>
#include <cstdint>
static constexpr wchar_t frameScreenProp[]=L"PhotoshopMenu.FrameKey.ScreenMode.v1";
static constexpr wchar_t frameSoloProp[]=L"PhotoshopMenu.FrameKey.ShiftSolo.v1";
static constexpr wchar_t frameEndpointClass[]=L"PhotoshopMenu.FrameKey.v1";
static constexpr wchar_t frameOwnerProp[]=L"PhotoshopMenu.FrameKey.Owner.v1";
static constexpr wchar_t frameRootProp[]=L"PhotoshopMenu.FrameKey.Root.v1";
static constexpr wchar_t frameFocusProp[]=L"PhotoshopMenu.FrameKey.Focus.v1";
static constexpr wchar_t frameIdProp[]=L"PhotoshopMenu.FrameKey.Id.v1";
static constexpr wchar_t frameEpochProp[]=L"PhotoshopMenu.FrameKey.Epoch.v1";
static constexpr wchar_t frameCurrentProp[]=L"PhotoshopMenu.FrameKey.Current.v1";
static constexpr wchar_t frameTickProp[]=L"PhotoshopMenu.FrameKey.Tick.v1";
static constexpr wchar_t frameHostProp[]=L"PhotoshopMenu.FrameKey.Host.v1";
static constexpr wchar_t frameBeginName[]=L"PhotoshopMenu.FrameKey.Begin.v1";
static constexpr wchar_t frameCommitName[]=L"PhotoshopMenu.FrameKey.Commit.v1";
static constexpr wchar_t frameRestoreName[]=L"PhotoshopMenu.FrameKey.Restore.v1";
static constexpr wchar_t frameMessageTimeProp[]=L"PhotoshopMenu.FrameKey.MessageTime.v1";
static constexpr wchar_t frameActiveProp[]=L"PhotoshopMenu.FrameKey.Active.v1";
static constexpr wchar_t frameReleaseName[]=L"PhotoshopMenu.FrameKey.Release.v1";
static constexpr wchar_t frameReleasedProp[]=L"PhotoshopMenu.FrameKey.Released.v1";
static constexpr wchar_t frameReleaseTimeProp[]=L"PhotoshopMenu.FrameKey.ReleaseTime.v1";
static constexpr wchar_t frameActiveRootProp[]=L"PhotoshopMenu.FrameKey.ActiveRoot.v1";
// H-10 / D-1: Shared-memory event claim ring + observe-only missed key notifications from PS UI threads.
static constexpr wchar_t capsClaimTickProp[]=L"PhotoshopMenu.Caps.ClaimTick.v1";
static constexpr wchar_t capsMissedName[]=L"PhotoshopMenu.Caps.Missed.v1";
static constexpr wchar_t keyMissedName[]=L"PhotoshopMenu.Key.Missed.v1";
static constexpr wchar_t tabFallbackName[]=L"PhotoshopMenu.Tab.Fallback.v2";
static constexpr wchar_t tabFallbackFocusProp[]=L"PhotoshopMenu.Tab.Focus.v1";
static constexpr wchar_t tabLayerClickProp[]=L"PhotoshopMenu.Tab.LayerClick.v2";
static constexpr wchar_t tabLayerTickProp[]=L"PhotoshopMenu.Tab.LayerTick.v1";
static constexpr wchar_t tabEditHostProp[]=L"PhotoshopMenu.Tab.EditHost.v2";
static constexpr wchar_t tabPreparedTickProp[]=L"PhotoshopMenu.Tab.Prepared.v3";
static constexpr wchar_t tabFallbackTickProp[]=L"PhotoshopMenu.Tab.Tick.v1";
static constexpr wchar_t tabPressFocusProp[]=L"PhotoshopMenu.Tab.PressFocus.v2";
static constexpr wchar_t tabPressEpochProp[]=L"PhotoshopMenu.Tab.PressEpoch.v2";
static constexpr wchar_t tabPressXProp[]=L"PhotoshopMenu.Tab.PressX.v2";
static constexpr wchar_t tabPressYProp[]=L"PhotoshopMenu.Tab.PressY.v2";
static constexpr wchar_t tabPressIdProp[]=L"PhotoshopMenu.Tab.PressId.v2";
static constexpr wchar_t tabRouteProp[]=L"PhotoshopMenu.Tab.Route.v1";
enum TabRoute : unsigned { TabQueue=1, TabKeyboard=2, TabSecondary=3, TabReclassified=4, TabActivation=5, TabChromeOnly=6 };
static constexpr wchar_t tabPressTimeProp[]=L"PhotoshopMenu.Tab.PressTime.v2";
static constexpr wchar_t tabPressDelegationProp[]=L"PhotoshopMenu.Tab.DelegationId.v1";
static constexpr ULONGLONG tabLayerDeadlineMs=450;
// Maximum age in the PS queue for an exact armed edit or a verified
// unclaimed workspace Tab. A posted recovery still expires after 250 ms.
static constexpr ULONGLONG tabQueueDeadlineMs=1000;
// Zero is reserved for a missing property. Preserve signed desktop coordinates.
static inline HANDLE tabCoordinate(LONG value) {
    return reinterpret_cast<HANDLE>(ULONG_PTR(DWORD(value))+1);
}
static constexpr wchar_t capsClaimMapPrefix[]=L"Local\\PhotoshopMenu.CapsClaim.v1.";
static constexpr std::size_t claimRingCapacity = 64;
// Preserve the existing ABI and the two legacy decisions. Only a plain Tab
// with no positive evidence of an input owner can be reconsidered by PS.
enum TabDecision : std::uint32_t {
    TabUnseen=0, TabConsumed=1, TabNativeInput=2, TabNativeChord=3, TabRecheck=4, TabChromeAnnounced=5
};
static inline TabDecision tabDecision(bool consumed,bool chord,bool nativeInput) {
    return consumed?TabConsumed:chord?TabNativeChord:nativeInput?TabNativeInput:TabRecheck;
}
static inline bool tabCanRecover(std::uint32_t decision) {
    return decision==TabUnseen || decision==TabRecheck;
}
struct ClaimEntry {
    std::atomic<std::uint64_t> seq;        // odd = write in progress, even > 0 = committed
    std::atomic<std::uint64_t> tickMs;
    std::atomic<std::uint32_t> vk;
    std::atomic<std::uint32_t> messageTime;
    std::atomic<std::uint32_t> decision;   // TabDecision for Tab, 1/2 for other keys
    std::atomic<std::uint32_t> reserved;
};
struct CapsClaimShared {
    std::atomic<std::uint64_t> claimTickMs;
    std::atomic<std::uint64_t> claimSeq;
    std::atomic<std::uint32_t> capsTimeMs;
    std::atomic<std::uint32_t> reserved;
    std::atomic<std::uint64_t> claimHead;
    ClaimEntry ring[claimRingCapacity];
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "CapsClaimShared must be lock-free");
static_assert(std::atomic<std::uint32_t>::is_always_lock_free, "CapsClaimShared must be lock-free");

// Single-producer (hook thread) lock-free write into the shared claim ring.
static inline void recordKeyClaim(CapsClaimShared* shared, std::uint32_t vk, std::uint32_t messageTime, std::uint64_t tickMs, std::uint32_t decision) {
    if (!shared) return;
    const std::uint64_t idx = shared->claimHead.fetch_add(1, std::memory_order_relaxed);
    ClaimEntry& slot = shared->ring[idx % claimRingCapacity];
    const std::uint64_t prevSeq = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(prevSeq + 1, std::memory_order_release);
    slot.vk.store(vk, std::memory_order_relaxed);
    slot.messageTime.store(messageTime, std::memory_order_relaxed);
    slot.tickMs.store(tickMs, std::memory_order_relaxed);
    slot.decision.store(decision, std::memory_order_relaxed);
    slot.seq.store(prevSeq + 2, std::memory_order_release);
}

// Lock-free reader (PS UI thread or MenuHost). Returns 0=unclaimed, 1=consumed, 2=passed.
static inline std::uint32_t lookupKeyClaim(const CapsClaimShared* shared, std::uint32_t vk, std::uint32_t messageTime, std::uint64_t nowMs, bool queuedTab=false) {
    if (!shared) return 0;
    const std::uint64_t head = shared->claimHead.load(std::memory_order_acquire);
    const std::uint64_t count = head < claimRingCapacity ? head : claimRingCapacity;
    for (std::uint64_t back = 1; back <= count; ++back) {
        const ClaimEntry& slot = shared->ring[(head - back) % claimRingCapacity];
        const std::uint64_t s1 = slot.seq.load(std::memory_order_acquire);
        if (s1 == 0 || (s1 & 1u) != 0) continue;
        const std::uint32_t svk = slot.vk.load(std::memory_order_relaxed);
        const std::uint32_t stime = slot.messageTime.load(std::memory_order_relaxed);
        const std::uint64_t stick = slot.tickMs.load(std::memory_order_relaxed);
        const std::uint32_t sdec = slot.decision.load(std::memory_order_relaxed);
        const std::uint64_t s2 = slot.seq.load(std::memory_order_acquire);
        if (s1 != s2 || svk != vk) continue;
        const bool tickMatch = (stick > 0 && nowMs >= stick && (nowMs - stick) <=
                                (queuedTab ? tabQueueDeadlineMs : 250u));
        // A nearby press may be the first one missed by the low-level hook.
        // For observation-only keys a slow PS queue can retain the exact event.
        // External slow LL hooks can shift MSG::time slightly after KBDLLHOOKSTRUCT::time;
        // accept a tight forward skew [-2, +25]ms for Tab without matching an earlier or 40ms+ later press.
        if (stime && messageTime) {
            if (vk == VK_TAB) {
                const auto delta = static_cast<std::int32_t>(messageTime - stime);
                if (delta >= -2 && delta <= 25 && tickMatch) return sdec;
            } else if (stime == messageTime) {
                return sdec;
            }
        } else if (tickMatch) return sdec;
    }
    return 0;
}

// V2 lock-free single-writer shared channels (independent from CapsClaim.v1 to stay
// ABI-safe when an older pinned InputContext.dll is still resident in Photoshop).
static constexpr wchar_t tabHostMapPrefix[]=L"Local\\PhotoshopMenu.TabHost.v1.";
static constexpr wchar_t psInputMapPrefix[]=L"Local\\PhotoshopMenu.PsInput.v1.";

static constexpr std::uint32_t TabHostEnabled      = 1u << 0;
static constexpr std::uint32_t TabHostMapped       = 1u << 1;
static constexpr std::uint32_t TabHostLayerMapped  = 1u << 2;
static constexpr std::uint32_t TabHostAllowRecover = 1u << 3;
static constexpr std::uint32_t TabHostGuardActive  = 1u << 4;
static constexpr std::uint32_t TabHostInputActive  = 1u << 5;

// A single seqlock publication binds the physical roles to the focus evidence.
// Keep the original mapping layout. A legacy host without the marker used Tab.
static constexpr std::uint32_t TabHostRoles = 1u << 6;
static constexpr std::uint32_t TabHostPrefixActive = 1u << 7;
static inline std::uint32_t tabRoleFlags(int menu,int prefix){
    return TabHostRoles | (std::uint32_t(menu&255)<<8) | (std::uint32_t(prefix&255)<<16);
}
static inline unsigned menuRoleKey(std::uint32_t flags){return flags&TabHostRoles?(flags>>8)&255:VK_TAB;}
static inline unsigned comboRoleKey(std::uint32_t flags){return flags&TabHostRoles?(flags>>16)&255:VK_CAPITAL;}
static inline bool fallbackCandidate(WPARAM key){
    return key==VK_TAB || key==VK_CAPITAL || key==VK_OEM_3 || key==VK_SPACE ||
        (key>=VK_F1 && key<=VK_F24);
}

struct TabHostState {
    std::uint32_t flags=0;
    std::uint64_t activeRoot=0;
    std::uint64_t fallbackFocus=0;
    std::uint64_t updatedTickMs=0;
    bool valid=false;
};

struct TabDelegation {
    std::uint64_t id=0;
    std::uint64_t root=0;
    std::uint64_t edit=0;
    std::uint64_t panel=0;
    std::uint64_t tickMs=0;
    std::uint32_t msgTime=0;
    bool valid=false;
};

struct TabHostShared {
    // Section 1: written solely by HotkeyHost controlThread.
    std::atomic<std::uint64_t> stateSeq;
    std::atomic<std::uint32_t> flags;
    std::atomic<std::uint32_t> rawTabTime;  // former reserved0, WM_INPUT time for WH_KEYBOARD
    std::atomic<std::uint64_t> activeRoot;
    std::atomic<std::uint64_t> fallbackFocus;
    std::atomic<std::uint64_t> updatedTickMs;
    // Section 2: written solely by HotkeyHost hookThread before passing Layer Edit Tab.
    std::atomic<std::uint64_t> delegationSeq;
    std::atomic<std::uint64_t> delegationId;
    std::atomic<std::uint64_t> delegationRoot;
    std::atomic<std::uint64_t> delegationEdit;
    std::atomic<std::uint64_t> delegationPanel;
    std::atomic<std::uint64_t> delegationTickMs;
    std::atomic<std::uint32_t> delegationMsgTime;
    std::atomic<std::uint32_t> reserved1;
};

static constexpr std::uint32_t PsInputFocusPolicy      = 1u << 0;
static constexpr std::uint32_t PsInputCanvasText       = 1u << 1;
static constexpr std::uint32_t PsInputEntryPending     = 1u << 2;
static constexpr std::uint32_t PsInputComposition      = 1u << 3;
static constexpr std::uint32_t PsInputTypeToolKnown    = 1u << 4;
static constexpr std::uint32_t PsInputTypeToolActive   = 1u << 5;
static constexpr std::uint32_t PsInputProtectedSurface = 1u << 6;
static constexpr std::uint32_t PsInputLayerList        = 1u << 7;

struct PsInputSnapshot {
    std::uint64_t updatedTickMs=0;
    std::uint64_t rootHwnd=0;
    std::uint64_t focusHwnd=0;
    std::uint64_t inputEpoch=0;
    std::uint32_t flags=0;
    bool valid=false;
};

struct PsInputShared {
    // Written solely by Photoshop main UI thread in InputContext.dll.
    std::atomic<std::uint64_t> seq;
    std::atomic<std::uint64_t> updatedTickMs;
    std::atomic<std::uint64_t> rootHwnd;
    std::atomic<std::uint64_t> focusHwnd;
    std::atomic<std::uint64_t> inputEpoch;
    std::atomic<std::uint32_t> flags;
    std::atomic<std::uint32_t> reserved;
};

static inline void publishTabHostState(TabHostShared* shared, std::uint32_t flags,
                                       std::uint64_t activeRoot, std::uint64_t fallbackFocus,
                                       std::uint64_t tickMs) {
    if (!shared) return;
    const auto prev = shared->stateSeq.load(std::memory_order_relaxed);
    shared->stateSeq.store(prev + 1, std::memory_order_release);
    shared->flags.store(flags, std::memory_order_relaxed);
    shared->activeRoot.store(activeRoot, std::memory_order_relaxed);
    shared->fallbackFocus.store(fallbackFocus, std::memory_order_relaxed);
    shared->updatedTickMs.store(tickMs, std::memory_order_relaxed);
    shared->stateSeq.store(prev + 2, std::memory_order_release);
}

static inline TabHostState readTabHostState(const TabHostShared* shared) {
    TabHostState out{};
    if (!shared) return out;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto s1 = shared->stateSeq.load(std::memory_order_acquire);
        if (s1 == 0 || (s1 & 1u) != 0) continue;
        out.flags = shared->flags.load(std::memory_order_relaxed);
        out.activeRoot = shared->activeRoot.load(std::memory_order_relaxed);
        out.fallbackFocus = shared->fallbackFocus.load(std::memory_order_relaxed);
        out.updatedTickMs = shared->updatedTickMs.load(std::memory_order_relaxed);
        const auto s2 = shared->stateSeq.load(std::memory_order_acquire);
        if (s1 == s2) { out.valid = true; return out; }
    }
    return {};
}

static inline void publishTabDelegation(TabHostShared* shared, std::uint64_t id,
                                        std::uint64_t root, std::uint64_t edit,
                                        std::uint64_t panel, std::uint64_t tickMs,
                                        std::uint32_t msgTime) {
    if (!shared) return;
    const auto prev = shared->delegationSeq.load(std::memory_order_relaxed);
    shared->delegationSeq.store(prev + 1, std::memory_order_release);
    shared->delegationId.store(id, std::memory_order_relaxed);
    shared->delegationRoot.store(root, std::memory_order_relaxed);
    shared->delegationEdit.store(edit, std::memory_order_relaxed);
    shared->delegationPanel.store(panel, std::memory_order_relaxed);
    shared->delegationTickMs.store(tickMs, std::memory_order_relaxed);
    shared->delegationMsgTime.store(msgTime, std::memory_order_relaxed);
    shared->delegationSeq.store(prev + 2, std::memory_order_release);
}

static inline TabDelegation readTabDelegation(const TabHostShared* shared) {
    TabDelegation out{};
    if (!shared) return out;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto s1 = shared->delegationSeq.load(std::memory_order_acquire);
        if (s1 == 0 || (s1 & 1u) != 0) continue;
        out.id = shared->delegationId.load(std::memory_order_relaxed);
        out.root = shared->delegationRoot.load(std::memory_order_relaxed);
        out.edit = shared->delegationEdit.load(std::memory_order_relaxed);
        out.panel = shared->delegationPanel.load(std::memory_order_relaxed);
        out.tickMs = shared->delegationTickMs.load(std::memory_order_relaxed);
        out.msgTime = shared->delegationMsgTime.load(std::memory_order_relaxed);
        const auto s2 = shared->delegationSeq.load(std::memory_order_acquire);
        if (s1 == s2) { out.valid = true; return out; }
    }
    return {};
}

static inline void publishPsInputState(PsInputShared* shared, std::uint64_t tickMs,
                                       std::uint64_t rootHwnd, std::uint64_t focusHwnd,
                                       std::uint64_t inputEpoch, std::uint32_t flags) {
    if (!shared) return;
    const auto prev = shared->seq.load(std::memory_order_relaxed);
    shared->seq.store(prev + 1, std::memory_order_release);
    shared->updatedTickMs.store(tickMs, std::memory_order_relaxed);
    shared->rootHwnd.store(rootHwnd, std::memory_order_relaxed);
    shared->focusHwnd.store(focusHwnd, std::memory_order_relaxed);
    shared->inputEpoch.store(inputEpoch, std::memory_order_relaxed);
    shared->flags.store(flags, std::memory_order_relaxed);
    shared->seq.store(prev + 2, std::memory_order_release);
}

static inline PsInputSnapshot readPsInputState(const PsInputShared* shared) {
    PsInputSnapshot out{};
    if (!shared) return out;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto s1 = shared->seq.load(std::memory_order_acquire);
        if (s1 == 0 || (s1 & 1u) != 0) continue;
        out.updatedTickMs = shared->updatedTickMs.load(std::memory_order_relaxed);
        out.rootHwnd = shared->rootHwnd.load(std::memory_order_relaxed);
        out.focusHwnd = shared->focusHwnd.load(std::memory_order_relaxed);
        out.inputEpoch = shared->inputEpoch.load(std::memory_order_relaxed);
        out.flags = shared->flags.load(std::memory_order_relaxed);
        const auto s2 = shared->seq.load(std::memory_order_acquire);
        if (s1 == s2) { out.valid = true; return out; }
    }
    return {};
}
