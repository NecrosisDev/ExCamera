#pragma once
#include "native_widget_contract.h"
#include "settings_draft.h"
#include "settings_sections.h"
#include "native_scroll_coordinates.h"
#include <atomic>
#include <vector>

namespace panel {
// Extends native Settings and its scrolling Controls pane. No extra form/renderer.
class NativeSettingsIntegration {
public:
    // The most elements one form's table holds while ExCamera owns it: what the builder may write (add) and so
    // what the reader of a live table must admit (mod/panel.inl nativeSettingsTable).
    static constexpr int elementCapacity = 160;
    struct Table { NativeElement* data = nullptr; int count = 0; };
    using NativeHandler = int (*)(NativeElement*, unsigned, uint32_t, uint32_t);
    NativeHandler checkboxHandler = nullptr;
    std::function<bool(uintptr_t, NativeScrollGeometry&)> scrollGeometry;
    struct CheckboxDiagnostics { uint64_t correctedReleases, zeroScrollReleases, rejectedCoordinates, nativeActions; };
    CheckboxDiagnostics checkboxDiagnostics() const;
    // The Mod Settings pane at its last rebuild: scroll position (thousandths), content height, shown height,
    // if F8 opened the form, and how many times a kept position was corrected.
    struct ScrollDiagnostics { int permille, extent, view; bool openedFromKey; unsigned resets; };
    ScrollDiagnostics scrollDiagnostics() const;
    struct Panes { uintptr_t graphics = 0, controls = 0, controller = 0; };
    // A native form's frame in UI units; the panes copy the root's width when the game opens Settings.
    struct Frame { int x = 0, y = 0, width = 0, height = 0; };
    std::function<bool(uintptr_t, Frame&)> frame;
    std::function<void(uintptr_t, const Frame&)> setFrame;
    std::function<uintptr_t()> current;
    std::function<int(uintptr_t)> contains;
    std::function<Table(uintptr_t)> table;
    std::function<Table()> rootBasis, controlsBasis, controllerBasis;
    std::function<void(uintptr_t, const NativeElement*, int)> replace;
    std::function<Panes(uintptr_t)> panes;
    std::function<void(uintptr_t, bool)> visible;
    std::function<bool(uintptr_t)> scrolling;
    std::function<void(uintptr_t, bool)> setScrolling;
    std::function<int(uintptr_t)> contentHeight;
    std::function<void(uintptr_t, int)> setContentHeight;
    std::function<void(uintptr_t, float)> setVerticalScroll; // a pane's scroll position, 0 (top) to 1 (end)
    std::function<int()> scale;
    std::function<bool()> mouseHeld; // active native-slider drag keeps its descriptor stable
    std::function<bool(int)> gameKey; // the game's own Controls use this key (Kick, Jump, Swap shoulder refuse it)
    std::function<void()> openNative;
    std::function<void(uintptr_t)> closeNative;
    std::function<bool(uintptr_t)> accepted;
    std::function<ModSettings()> settings;
    std::function<void(const ModSettings&, const ModSettings&)> apply;
    std::function<void()> onClosed;
    bool modsByMod = false;                     // Mod Settings listed by mod rather than by category
    std::function<void(bool)> saveModsByMod;    // remembers that choice
    std::function<void()> requestRedraw; // Admitted native redraw request, not geometry.
    // Tabs the Exanima Lua runtime (ScriptRuntime.dll, settings tabs version 1) asks this form to host, such as
    // its "Mod Settings" tab. Row must match the runtime's settingstabs::Row exactly. All calls stay on the GUI
    // thread; a missing runtime leaves these null and the form exactly as before.
    struct HostedRow { int id = -1, kind = 5; const wchar_t* label = nullptr; const wchar_t* value = nullptr;
                       int steps = 0; float position = 0; int checked = 0, inactive = 0; };
    struct RuntimeTabs {
        int (*open)() = nullptr;
        int (*title)(int tab, wchar_t* out, int room) = nullptr;
        int (*rows)(int tab, int page, HostedRow* out, int room) = nullptr;
        void (*change)(int tab, int page, int id, int kind, int delta, float position, int checked, int key) = nullptr;
        void (*event)(int tab, int event) = nullptr;
        int (*help)(int id, wchar_t* out, int capacity) = nullptr; // optional: Mod Settings rows only
        int (*category)(int id, wchar_t* out, int capacity) = nullptr; // optional: a mod section's category
        bool ready() const { return open && title && rows && change && event; }
    } runtimeTabs;

    uintptr_t handle() const;
    bool retired() const;
    bool failed() const;
    void fail();
    // Restore the game's Settings table after a refusal only if its current
    // form and root table are still verifiably owned by ExCamera.
    bool recoverFault();
    uintptr_t faultAt = 0; // return address of the first fail(), 0 while healthy
    // ExCamera row callbacks reached, value-button steps taken, and the kind<<24 | flags of the last refused
    // control.
    unsigned dispatches = 0, steps = 0, refusedFlags = 0;
#if FP_DEV_TOOLS
    int selectedPage() const;
    void devSelectPage(int value) { pendingDevPage.store(value, std::memory_order_release); }
#endif
    bool widenedFrame() const; // the Settings form currently carries the five-tab width
    bool vrTab = true; // false in a build without the headset code: the VR tab is not shown, its page never reached
    const std::array<Frame, 4>& seenFrames() const; // root, Graphics, Controls, Controller as last read at adoption
    int seenFrameScale() const;                     // hundredths of the factor the game holds the frames at
    int captureTarget() const;
    bool completeCapture(int key);
    void tick(bool stop = false, bool want = false);
    void observe();
    bool callbackActive() const; // nested native maintenance must not retire a live action

private:
    static constexpr int capacity = elementCapacity, none = -1, pageEvent = 1000;
    uintptr_t root = 0;
    Panes children;
    // The Mod Settings list and its details need more width than the game's two tabs: the form and its panes
    // grow by widthGain while owned.
    // Pages 0 and 1 (gamePages) are the game's own Graphics and Controls tabs. The Mod Settings pages follow
    // them on the tab strip and are numbered from firstModPage: up to two, pages 5 and 6. Nothing is numbered
    // 2-4 (they were ExCamera's former own tabs); the numbers stay because dev-page.txt names pages by them.
    // tabCount is one past the last page number in use.
    static constexpr int nativeWidth = 434, nativeHeight = 536, gamePages = 2, firstModPage = 5, maxTabs = 7,
                         hostedCaptureRow = 4000, sectionPicker = 9;
    int widthGain = 100, tabCount = firstModPage;
    std::array<int, maxTabs - firstModPage> hostedPages{};          // runtime tab index for page firstModPage + i
    std::array<std::wstring, maxTabs - firstModPage> hostedTitles{};
    int hostedCaptureTab = -1, hostedCaptureId = -1;
    int ownHelpId = -1; // ExCamera's last-used row: its help shows under the details
    // Why the key last pressed for captureNoteRow was refused; shown in the help line only while that row's
    // capture is still waiting, so it goes when the capture ends however it ends.
    int captureNoteRow = -1;
    std::wstring captureNote;
    int hostedHelpTab = -1, hostedHelpId = -1; // the hosted row last used: its help shows under the page
    std::array<int, 16> hostedSection{}; // per runtime tab: which mod's section its page shows
    void hostedEvent(int tab, int event);
    void cancelHosted();  // Cancel or F8: the hosted tabs hear cancelled, once
    void finishApply();   // an accepted Apply: the draft goes to the mod, then the hosted tabs hear applied
    void endHosted();     // the form is going: an Apply still queued is finished, then cancelled if owed, closed
    void hostedRows(std::vector<NativeElement>& out, int& lines);
    int ownSectionCount() const;
    std::vector<const wchar_t*> ownCategories() const;
    static constexpr int sectionTitle = -1000; // a details line that is section k's title: sectionTitle - k
    static constexpr int headerLine = -2000;   // a details line that is sub-header n: headerLine - n
    static const OwnSection& ownSection(int index);
    std::array<Frame, 4> originalFrames{}, frames{};
    int frameScale = 0;
    bool widened = false;
    DWORD thread = 0;
    bool fault = false, dirty = false, controlsOwned = false, wanted = false, openedFromKey = false,
         closing = false, applyQueued = false, deferUntilMouseRelease = false, updating = false, valueRedraw = false;
    unsigned callbackDepth = 0, handlerDepth = 0;
#if FP_DEV_TOOLS
    bool devPageOverride = false;
    std::atomic<int> pendingDevPage{none}, publishedPage{0};
    void setPage(int value) { page = value; publishedPage.store(value, std::memory_order_release); }
#else
    void setPage(int value) { page = value; }
#endif
    std::atomic<bool> publishedFailed{false}, publishedApplyQueued{false};
    std::atomic<uintptr_t> publishedRoot{0};
    void setRoot(uintptr_t value) { root = value; publishedRoot.store(value, std::memory_order_release); }
    void setApplyQueued(bool value) { applyQueued = value; publishedApplyQueued.store(value, std::memory_order_release); }
    std::atomic<uint64_t> correctedReleases{0}, zeroScrollReleases{0}, rejectedCoordinates{0}, nativeActions{0};
    ModSettings acceptedInitial, acceptedValue;
    int page = 0, captureRow = none, rootCount = 0, controlCount = 0, baseCount = 44,
        originalExtent = 0, extentScale = 4, builtChildPage = -1;
    bool baseSaved = false, scrollOwned = false, originalScrolling = false;
    std::array<NativeElement, 44> originalControls{};
    SettingsDraft transaction;
    FormEnding ending; // which of applied/cancelled the hosted tabs have heard for this form
    std::array<void (*)(NativeElement*), 9> originals{};
    // hosted: the runtime tab a hosted row belongs to (row is then the runtime's row id), hostedKind its Row kind.
    struct Action { int row = none, delta = 0; bool slider = false, capture = false; int hosted = none, hostedKind = 0; };
    std::array<Action, capacity> rootActions{}, controlActions{};
    std::array<NativeText, capacity> rootText{}, controlText{};
    inline static NativeSettingsIntegration* callbackOwner = nullptr;

    template<int Index> static int checkboxEvent(NativeElement* e, unsigned event, uint32_t first, uint32_t second);
    template<int Index> static int checkboxEventGuarded(NativeSettingsIntegration* self, NativeElement* e, unsigned event, uint32_t first, uint32_t second);
    template<size_t... I> static auto checkboxHandlers(std::index_sequence<I...>);
    void installCheckboxHandlers();
    template<int Index, bool Controls> static void activated(NativeElement* e);
    template<int Index, bool Controls> static void guardedDispatch(NativeSettingsIntegration* self, NativeElement* e);
    template<int Index, bool Controls> static void dispatch(NativeSettingsIntegration* self, NativeElement* e);
    template<bool Controls, size_t... I> static auto callbacks(std::index_sequence<I...>);
    static NativeElement unscaled(NativeElement live, const NativeElement& canonical);
    bool nativeRoot(Table live, Table source) const;
    bool nativeKeyboard(Table t) const;
    bool ownedRoot(Table t) const;
    bool ownedControls(Table t) const;
    bool nativeController(Table t) const;
    template<bool Controls> void add(std::vector<NativeElement>& out, int id, int delta,
                                     int x, int y, int width, const std::wstring& text,
                                     unsigned kind = 1, unsigned flags = 0,
                                     bool slider = false, float position = 0.f, int steps = 0);
    // Each native separator uses the game's text-centering appearance bits.
    // Keep text and controls inside the scrollable pane's content coordinates.
    void divider(std::vector<NativeElement>& out,const wchar_t* title,bool first=false);
    void captureRowWidget(std::vector<NativeElement>& out,int id,int y);
    // The row is laid out in the column from columnX, columnWidth units wide (the Mod Settings detail pane).
    template<bool Controls> void row(std::vector<NativeElement>& out,int id,int y);
    int columnX = 16, columnWidth = 354;
    static constexpr int layoutToggle = -2; // the Mod Settings list's by-category / by-mod switch
    static constexpr int groupHeader = -10;  // a collapsed mods header g in the list: groupHeader - g
    static constexpr int listLines = 14;     // list lines the pane shows without scrolling at the game's sizes
    int expandedModGroup = 0;
    void serviceTick(bool stop, bool want);
    void refreshStatusCaptions(const ModSettings& live);
    void liveValue(int slider, const std::wstring& value);
    void hoverHelp();
    void widen();
    void narrow();
    void holdWidened();
    void insetScrollPane(bool inset);
    void takeScroll();
    void settleScroll(int shownKey, bool scrollBar);
    void returnScroll();
    float originalScroll = 0.f; // the pane's scroll position when ExCamera took it
    int scrollShown = none;     // the page and section the pane's position belongs to
    std::array<std::atomic<int>, 4> seenScroll{};
    std::atomic<unsigned> scrollResets{0};
    Frame paneHome{};
    bool paneInset = false;
    std::array<Frame, 4> widenedFrames{}; // root, Graphics, Controls, Controller as widen() set them

    void rebuildRoot();
    void rebuildControls(Table live);
    void restore();
    void retire();
    int baselineExtent() const;
};
} // namespace panel
