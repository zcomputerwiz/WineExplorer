// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\looks.txt: what XAML draws beside plain colours, for a recorder that takes the screen from outside
// (looks-rec.c). On the left black and white stripes of 40 px with acrylic patches over them; on the right a grey area
// over which a flyout, a menu, a combo box, a tooltip and a dialog open and close. Logs the places in the window, and a
// time in milliseconds of the performance counter (the recorder's clock too) at each call and event. At "looks inactive"
// the recorder takes the foreground for a moment: acrylic then shows its fallback colour on Windows.
#include "pch.h"
#include <vector>
#include <roapi.h>
#include <wrl/wrappers/corewrappers.h>
#pragma comment(lib, "runtimeobject.lib")

namespace Wrappers = Microsoft::WRL::Wrappers;

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Controls::Primitives;
using namespace Windows::UI::Xaml::Media;

static DispatcherTimer^ timer;
static Grid^ root;
static Button^ anchor;
static ComboBox^ combo;
static ToolTip^ tip;
static Flyout^ flyout;
static MenuFlyout^ menu;
static ContentDialog^ dialog;
static int ticks;
static bool acrylicOnly;   /* looks.txt holds "acrylic": the patches alone, for looks-host.c, which closes the window */

static String^ Now()
{
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    wchar_t text[40];
    swprintf_s(text, L"%.1f", count.QuadPart * 1000.0 / frequency.QuadPart);
    return ref new String(text);
}

static void Say(String^ what) { Log(L"looks " + what + L" at " + Now()); }

static String^ Place(FrameworkElement^ e)
{
    auto p = e->TransformToVisual(nullptr)->TransformPoint(Point(0, 0));
    wchar_t text[80];
    swprintf_s(text, L"%.1f,%.1f size %.1fx%.1f", p.X, p.Y, e->ActualWidth, e->ActualHeight);
    return ref new String(text);
}

static Windows::UI::Color Argb(unsigned int c)
{
    return Windows::UI::ColorHelper::FromArgb((unsigned char)(c >> 24), (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c);
}

static String^ Hex(Windows::UI::Color c)
{
    wchar_t text[16];
    swprintf_s(text, L"%02x%02x%02x%02x", c.A, c.R, c.G, c.B);
    return ref new String(text);
}

static Border^ Patch(String^ name, int row, Brush^ brush)
{
    auto b = ref new Border();
    b->Name = name;
    b->Width = 240;
    b->Height = 80;
    b->Margin = Thickness(40, 20 + 100 * row, 0, 0);
    b->HorizontalAlignment = HorizontalAlignment::Left;
    b->VerticalAlignment = VerticalAlignment::Top;
    b->Background = brush;
    return b;
}

static AcrylicBrush^ Acrylic(AcrylicBackgroundSource source, unsigned int tint, double opacity)
{
    auto b = ref new AcrylicBrush();
    b->BackgroundSource = source;
    b->TintColor = Argb(tint);
    b->TintOpacity = opacity;
    b->FallbackColor = Argb(0xff00a000);
    return b;
}

/* the open popups: what they hold and where */
static void Popups(String^ what)
{
    auto popups = VisualTreeHelper::GetOpenPopups(Window::Current);
    Log(L"looks popups " + what + L" " + popups->Size.ToString());
    for (unsigned int i = 0; i < popups->Size; i++)
        if (auto child = dynamic_cast<FrameworkElement^>(popups->GetAt(i)->Child))
        {
            String^ more = L"";
            /* a dialog's popup is as large as the window: its card is the element named BackgroundElement or Container */
            if (auto control = dynamic_cast<ContentDialog^>(child))
                for (int depth = 0, n = 1; depth < 6 && n; depth++)
                {
                    DependencyObject^ o = control;
                    for (int d = 0; d <= depth && o; d++) o = VisualTreeHelper::GetChildrenCount(o) ? VisualTreeHelper::GetChild(o, 0) : nullptr;
                    auto e = dynamic_cast<FrameworkElement^>(o);
                    if (!e) break;
                    more += L" | " + e->Name + L" " + Place(e);
                }
            Log(L"looks place " + what + L" " + child->GetType()->FullName + L" " + Place(child) + more);
        }
}

static String^ Names(Windows::Foundation::Collections::IVectorView<Popup^>^ popups)
{
    String^ names = popups->Size.ToString() + L":";
    for (unsigned int i = 0; i < popups->Size; i++) names += L" " + popups->GetAt(i)->Name;
    return names;
}

static void Lists(String^ when)
{
    try { Log(L"looks order " + when + L" by window " + Names(VisualTreeHelper::GetOpenPopups(Window::Current))); }
    catch (Exception^ e) { Log(L"looks order " + when + L" by window failed " + e->HResult.ToString()); }
    try { Log(L"looks order " + when + L" by root " + Names(VisualTreeHelper::GetOpenPopupsForXamlRoot(root->XamlRoot))); }
    catch (Exception^ e) { Log(L"looks order " + when + L" by root failed " + e->HResult.ToString()); }
}

/* two popups at once, made in code and put nowhere, the second one over the first: the order of the lists, both ways to
 * ask, at once and 1 s later */
static Popup^ two[2];

/* a third one, magenta, opened before the window has content; open until the other two close */
static Popup^ early;

static void Early()
{
    auto b = ref new Border();
    b->Width = 60;
    b->Height = 40;
    b->Background = ref new SolidColorBrush(Argb(0xffff00ff));
    early = ref new Popup();
    early->Name = L"early";
    early->Child = b;
    early->HorizontalOffset = 500;
    early->VerticalOffset = 500;
    try { early->IsOpen = true; }
    catch (Exception^ e) { Log(L"looks early open failed " + e->HResult.ToString()); }
    Log(L"looks early IsOpen " + early->IsOpen.ToString());
    Lists(L"before content");
}

static void Order()
{
    Say(L"order");
    for (int i = 0; i < 2; i++)
    {
        auto b = ref new Border();
        b->Width = 60;
        b->Height = 40;
        b->Background = ref new SolidColorBrush(Argb(i ? 0xff00ff00 : 0xffffff00));
        two[i] = ref new Popup();
        two[i]->Name = i ? L"second" : L"first";
        two[i]->Child = b;
        two[i]->HorizontalOffset = 700 + 20 * i;
        two[i]->VerticalOffset = 500 + 10 * i;
        two[i]->IsOpen = true;
    }
    Lists(L"at once");
}

static void OrderEnd()
{
    Lists(L"later");
    for (auto p : two) p->IsOpen = false;
    early->IsOpen = false;
    Say(L"order end");
}

static void Open(int which)
{
    switch (which)
    {
    case 0: Say(L"flyout open"); flyout->ShowAt(anchor); break;
    case 1: Say(L"menu open"); menu->ShowAt(anchor); break;
    case 2: Say(L"combo open"); combo->IsDropDownOpen = true; break;
    case 3: Say(L"tooltip open"); tip->IsOpen = true; break;
    case 4: Say(L"dialog open"); dialog->ShowAsync(); break;
    }
}

static void Close(int which)
{
    switch (which)
    {
    case 0: Say(L"flyout close"); flyout->Hide(); break;
    case 1: Say(L"menu close"); menu->Hide(); break;
    case 2: Say(L"combo close"); combo->IsDropDownOpen = false; break;
    case 3: Say(L"tooltip close"); tip->IsOpen = false; break;
    case 4: Say(L"dialog close"); dialog->Hide(); break;
    }
}

static String^ names[] = { L"flyout", L"menu", L"combo", L"tooltip", L"dialog" };

/* one tick every 500 ms: each of the five opens, is logged after 1.5 s, closes after 2 s, and the screen rests 1.5 s;
 * everything twice, the second time with what the first one loaded */
static void Tick()
{
    int t = ticks++, first = 14, each = 7, rounds = 2;
    if (t == 0)
    {
        for (unsigned int i = 0; i < root->Children->Size; i++)
            if (auto e = dynamic_cast<FrameworkElement^>(root->Children->GetAt(i)))
                if (e->Name->Length()) Log(L"looks place " + e->Name + L" " + Place(e));
        auto fresh = ref new AcrylicBrush();
        Log(L"looks new brush: transition " + (fresh->TintTransitionDuration.Duration / 10000).ToString() + L" ms, opacity " + fresh->TintOpacity.ToString() +
            L", source " + ((int)fresh->BackgroundSource).ToString() + L", tint " + Hex(fresh->TintColor) + L", fallback " + Hex(fresh->FallbackColor));
        auto settings = ref new Windows::UI::ViewManagement::UISettings();
        Log(L"looks animations " + settings->AnimationsEnabled.ToString() + L", advanced effects " + settings->AdvancedEffectsEnabled.ToString() +
            L", bounds " + Window::Current->Bounds.X.ToString() + L"," + Window::Current->Bounds.Y.ToString() + L" " +
            Window::Current->Bounds.Width.ToString() + L"x" + Window::Current->Bounds.Height.ToString());
    }
    if (t == 4 && !acrylicOnly)
    {
        Log(L"looks early IsOpen " + early->IsOpen.ToString());
        Lists(L"with content");
    }
    if (t == 6) Say(L"ready");
    if (acrylicOnly)
    {
        if (t == 50) Application::Current->Exit();
        return;
    }
    if (t == 8) Order();
    if (t == 10) OrderEnd();
    int k = t - first;
    if (k >= 0 && k < each * 5 * rounds)
    {
        int which = k / each % 5;
        if (k % each == 0) Open(which);
        if (k % each == 3) Popups(names[which]);
        if (k % each == 4) Close(which);
        return;
    }
    k -= each * 5 * rounds;
    if (k == 0) Say(L"inactive");
    if (k == 14)
    {
        /* last, because Windows 10 may end the program here */
        Say(L"null window");
        try { Log(L"looks null window " + Names(VisualTreeHelper::GetOpenPopups(nullptr))); }
        catch (Exception^ e) { Log(L"looks null window failed " + e->HResult.ToString()); }
        Say(L"exit");
        timer->Stop();
        Application::Current->Exit();
    }
}

/* With LocalState\tips.txt: tooltips that the keyboard opens and a slider's own one, for keys and a drag from outside. Logs
 * each change of what is open and where, of the focus and of the slider. */
static Slider^ slider;
static String^ shown;

static void TipsTick()
{
    String^ now = L"";
    auto popups = VisualTreeHelper::GetOpenPopups(Window::Current);
    for (unsigned int i = 0; i < popups->Size; i++)
        if (auto t = dynamic_cast<ToolTip^>(popups->GetAt(i)->Child))
        {
            auto text = dynamic_cast<TextBlock^>(t->Content);
            now += L" [" + (text ? text->Text : t->Content ? t->Content->ToString() : L"") + L" " + Place(t) + L"]";
        }
    now += L" slider " + slider->Value.ToString();
    if (now != shown) Log(L"tips open" + now + L" at " + Now());
    shown = now;
    if (++ticks == 10)
    {
        Log(L"tips place slider " + Place(slider));
        slider->KeyDown += ref new Input::KeyEventHandler([](Object^, Input::KeyRoutedEventArgs^) { Log(L"tips key at " + Now()); });
        slider->ValueChanged += ref new RangeBaseValueChangedEventHandler([](Object^, RangeBaseValueChangedEventArgs^ e) { Log(L"tips value " + e->NewValue.ToString() + L" at " + Now()); });
        Log(L"tips ready");
    }
    if (ticks == 450)
    {
        Log(L"tips exit");
        timer->Stop();
        Application::Current->Exit();
    }
}

static void RunTips()
{
    auto panel = ref new Canvas();
    panel->Background = ref new SolidColorBrush(Argb(0xff808080));
    for (int i = 0; i < 3; i++)
    {
        Control^ c;
        if (i == 1)
        {
            slider = ref new Slider();
            slider->Width = 300;
            slider->Value = 50;
            c = slider;
        }
        else
        {
            auto b = ref new Button();
            b->Content = i ? L"last" : L"first";
            auto t = ref new ToolTip();
            t->Content = i ? L"last tip" : L"first tip";
            if (i) t->Placement = PlacementMode::Bottom;
            ToolTipService::SetToolTip(b, t);
            c = b;
        }
        c->Name = i == 0 ? L"first" : i == 1 ? L"slider" : L"last";
        c->GotFocus += ref new RoutedEventHandler([](Object^ s, RoutedEventArgs^) { Log(L"tips focus " + safe_cast<FrameworkElement^>(s)->Name); });
        Canvas::SetLeft(c, 40);
        Canvas::SetTop(c, 100 + 100 * i);
        panel->Children->Append(c);
    }
    panel->RequestedTheme = ElementTheme::Light;
    Window::Current->Content = panel;
    Windows::UI::ViewManagement::ApplicationView::GetForCurrentView()->TryResizeView(Size(640, 480));
    Window::Current->Activate();
    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 1000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^) { TipsTick(); });
    timer->Start();
}

/* With LocalState\facts.txt: small questions with one answer each, logged, then the program closes.
 * inner: what a composable factory gives as the inner object when there is no outer one (C#/WinRT releases it always).
 * null setting: a setting set to null, there before or not; only this program's own settings, removed again. */
struct __declspec(uuid("ae814041-c531-43b4-bf99-12f506f7b01c")) IGridFactoryAbi : ::IInspectable
{
    virtual HRESULT __stdcall CreateInstance(::IInspectable* outer, ::IInspectable** inner, ::IInspectable** result) = 0;
};
struct __declspec(uuid("c1b81cc0-57cd-4f2f-b0a9-e1801b28f76b")) IPropertyMetadataFactoryAbi : ::IInspectable
{
    virtual HRESULT __stdcall CreateInstanceWithDefaultValue(::IInspectable* value, ::IInspectable* outer, ::IInspectable** inner, ::IInspectable** result) = 0;
};

static void LogInner(const wchar_t* name, HRESULT hr, ::IInspectable* inner, ::IInspectable* result)
{
    wchar_t text[200];
    ::IUnknown *a = nullptr, *b = nullptr;
    HSTRING cls = nullptr;
    if (inner) inner->QueryInterface(__uuidof(::IUnknown), (void**)&a);
    if (result) result->QueryInterface(__uuidof(::IUnknown), (void**)&b);
    if (inner) inner->GetRuntimeClassName(&cls);
    swprintf_s(text, L"facts inner %s: %08lx, inner %s, same pointer %d, same object %d, class %s", name, hr, inner ? L"there" : L"null",
               inner == result, a == b, WindowsGetStringRawBuffer(cls, nullptr));
    Log(ref new String(text));
    WindowsDeleteString(cls);
    if (a) a->Release();
    if (b) b->Release();
    if (inner) { swprintf_s(text, L"facts inner %s: references left %lu", name, inner->Release()); Log(ref new String(text)); }
    if (result) { swprintf_s(text, L"facts result %s: references left %lu", name, result->Release()); Log(ref new String(text)); }
}

static String^ Settings(String^ what, Windows::Foundation::Collections::IPropertySet^ values, Object^ value)
{
    String^ line = L"facts null setting " + what + L": ";
    try { line += L"Insert replaced " + values->Insert(L"facts", value).ToString(); }
    catch (Exception^ e) { line += L"Insert failed " + e->HResult.ToString(); }
    line += L", HasKey " + values->HasKey(L"facts").ToString() + L", size " + values->Size.ToString();
    try { line += values->Lookup(L"facts") ? L", Lookup a value" : L", Lookup null"; }
    catch (Exception^ e) { line += L", Lookup failed " + e->HResult.ToString(); }
    return line;
}

static void RunFacts()
{
    ::IInspectable *inner = nullptr, *result = nullptr;
    IGridFactoryAbi* grid = nullptr;
    IPropertyMetadataFactoryAbi* metadata = nullptr;
    HRESULT hr = RoGetActivationFactory(Wrappers::HStringReference(L"Windows.UI.Xaml.Controls.Grid").Get(), __uuidof(IGridFactoryAbi), (void**)&grid);
    if (SUCCEEDED(hr)) { hr = grid->CreateInstance(nullptr, &inner, &result); grid->Release(); }
    LogInner(L"Grid", hr, inner, result);
    inner = result = nullptr;
    hr = RoGetActivationFactory(Wrappers::HStringReference(L"Windows.UI.Xaml.PropertyMetadata").Get(), __uuidof(IPropertyMetadataFactoryAbi), (void**)&metadata);
    if (SUCCEEDED(hr)) { hr = metadata->CreateInstanceWithDefaultValue(nullptr, nullptr, &inner, &result); metadata->Release(); }
    LogInner(L"PropertyMetadata", hr, inner, result);

    auto local = Windows::Storage::ApplicationData::Current->LocalSettings;
    local->Values->Remove(L"facts");
    Log(Settings(L"not there before", local->Values, nullptr));
    Log(Settings(L"a value", local->Values, 1));
    Log(Settings(L"there before", local->Values, nullptr));
    local->Values->Remove(L"facts");
    auto composite = ref new Windows::Storage::ApplicationDataCompositeValue();
    Log(Settings(L"composite", composite, nullptr));
    Log(L"facts exit");

    Window::Current->Content = ref new Grid();
    Window::Current->Activate();
    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 20000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^) { Application::Current->Exit(); });
    timer->Start();
}

bool XamlProbe::RunLooksSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    if (GetFileAttributesW((folder + L"\\facts.txt")->Data()) != INVALID_FILE_ATTRIBUTES)
    {
        RunFacts();
        return true;
    }
    if (GetFileAttributesW((Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\tips.txt")->Data()) != INVALID_FILE_ATTRIBUTES)
    {
        RunTips();
        return true;
    }
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\looks.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;
    FILE* file = nullptr;
    char word[8] = {};
    if (!_wfopen_s(&file, path->Data(), L"r") && file)
    {
        fread(word, 1, 7, file);
        fclose(file);
    }
    acrylicOnly = !strcmp(word, "acrylic");

    root = ref new Grid();
    root->Background = ref new SolidColorBrush(Argb(0xff808080));
    for (int i = 0; i < 8; i++)
    {
        auto stripe = ref new Border();
        stripe->Width = 40;
        stripe->Margin = Thickness(40 * i, 0, 0, 0);
        stripe->HorizontalAlignment = HorizontalAlignment::Left;
        stripe->Background = ref new SolidColorBrush(Argb(i % 2 ? 0xffffffff : 0xff000000));
        root->Children->Append(stripe);
    }
    root->Children->Append(Patch(L"backdrop-half", 0, Acrylic(AcrylicBackgroundSource::Backdrop, 0xffff0000, 0.5)));
    root->Children->Append(Patch(L"backdrop-none", 1, Acrylic(AcrylicBackgroundSource::Backdrop, 0xffff0000, 0.0)));
    root->Children->Append(Patch(L"backdrop-full", 2, Acrylic(AcrylicBackgroundSource::Backdrop, 0xffff0000, 1.0)));
    root->Children->Append(Patch(L"host-half", 3, Acrylic(AcrylicBackgroundSource::HostBackdrop, 0xff0000ff, 0.5)));
    if (auto element = dynamic_cast<Brush^>(Application::Current->Resources->Lookup(L"SystemControlAcrylicElementBrush")))
        root->Children->Append(Patch(L"system-element", 4, element));

    anchor = ref new Button();
    anchor->Name = L"anchor";
    anchor->Content = L"anchor";
    anchor->HorizontalAlignment = HorizontalAlignment::Left;
    anchor->VerticalAlignment = VerticalAlignment::Top;
    anchor->Margin = Thickness(560, 260, 0, 0);
    root->Children->Append(anchor);
    combo = ref new ComboBox();
    combo->Name = L"combo";
    combo->Width = 160;
    for (int i = 0; i < 4; i++) combo->Items->Append(L"entry " + i.ToString());
    combo->SelectedIndex = 0;
    combo->HorizontalAlignment = HorizontalAlignment::Left;
    combo->VerticalAlignment = VerticalAlignment::Top;
    combo->Margin = Thickness(360, 260, 0, 0);
    root->Children->Append(combo);

    auto content = ref new Border();
    content->Width = 200;
    content->Height = 90;
    flyout = ref new Flyout();
    flyout->Placement = FlyoutPlacementMode::Bottom;
    flyout->Content = content;
    flyout->Opened += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"flyout opened"); });
    flyout->Closed += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"flyout closed"); });
    menu = ref new MenuFlyout();
    for (int i = 0; i < 3; i++)
    {
        auto item = ref new MenuFlyoutItem();
        item->Text = L"menu item " + i.ToString();
        menu->Items->Append(item);
    }
    menu->Placement = FlyoutPlacementMode::Bottom;
    menu->Opened += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"menu opened"); });
    menu->Closed += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"menu closed"); });
    combo->DropDownOpened += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"combo opened"); });
    combo->DropDownClosed += ref new EventHandler<Object^>([](Object^, Object^) { Say(L"combo closed"); });
    tip = ref new ToolTip();
    tip->Content = L"a tooltip";
    tip->Placement = PlacementMode::Bottom;
    ToolTipService::SetToolTip(anchor, tip);
    tip->Opened += ref new RoutedEventHandler([](Object^, RoutedEventArgs^) { Say(L"tooltip opened"); });
    tip->Closed += ref new RoutedEventHandler([](Object^, RoutedEventArgs^) { Say(L"tooltip closed"); });
    dialog = ref new ContentDialog();
    dialog->Title = L"a dialog";
    dialog->Content = L"with a line of text";
    dialog->PrimaryButtonText = L"yes";
    dialog->CloseButtonText = L"no";
    dialog->Opened += ref new TypedEventHandler<ContentDialog^, ContentDialogOpenedEventArgs^>([](ContentDialog^, ContentDialogOpenedEventArgs^) { Say(L"dialog opened"); });
    dialog->Closed += ref new TypedEventHandler<ContentDialog^, ContentDialogClosedEventArgs^>([](ContentDialog^, ContentDialogClosedEventArgs^) { Say(L"dialog closed"); });

    root->RequestedTheme = ElementTheme::Light;
    dialog->RequestedTheme = ElementTheme::Light;
    if (!acrylicOnly) Early();
    Window::Current->Content = root;
    Window::Current->Activated += ref new WindowActivatedEventHandler([](Object^, Windows::UI::Core::WindowActivatedEventArgs^ e)
        { Say(e->WindowActivationState == Windows::UI::Core::CoreWindowActivationState::Deactivated ? L"window deactivated" : L"window activated"); });
    Windows::UI::ViewManagement::ApplicationView::GetForCurrentView()->TryResizeView(Size(960, 620));
    Window::Current->Activate();

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 5000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^) { Tick(); });
    timer->Start();
    return true;
}
