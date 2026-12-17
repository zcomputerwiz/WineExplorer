// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
/* The extended title bar, as a session of its own: run instead of the pages when LocalState\titlebar.txt exists (the
 * pages' expected lines depend on the standard title bar). The view is extended before it is shown, as the Calculator
 * does, then restored, extended again, resized and made full screen; every LayoutMetricsChanged and IsVisibleChanged is
 * logged where it comes, and the metrics, the window's bounds and the content's size after each step.
 *
 * With LocalState\fullscreen.txt instead, the same for full screen mode: entered before the window is shown, twice, with
 * and without the standard title bar, resized while full; then what is drawn over the caption buttons (a tooltip and a
 * popup of the application's, for a picture). */
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::Foundation;
using namespace Windows::UI::ViewManagement;
using namespace Windows::UI::Xaml;

static CoreApplicationViewTitleBar^ bar;
static Controls::Grid^ root;
static Controls::Border^ strip;
static DispatcherTimer^ timer;
static int step;

static String^ YesNo(bool b) { return b ? L"yes" : L"no"; }

static String^ State()
{
    auto b = Window::Current->Bounds;
    auto v = ApplicationView::GetForCurrentView()->VisibleBounds;
    return L"extend " + YesNo(bar->ExtendViewIntoTitleBar) + L", visible " + YesNo(bar->IsVisible) + L", height " +
           bar->Height.ToString() + L", insets " + bar->SystemOverlayLeftInset.ToString() + L" " +
           bar->SystemOverlayRightInset.ToString() + L", bounds " + b.Width.ToString() + L"x" + b.Height.ToString() +
           L", visible bounds " + v.Width.ToString() + L"x" + v.Height.ToString() + L" below " + (v.Y - b.Y).ToString() +
           L", content " + root->ActualWidth.ToString() + L"x" + root->ActualHeight.ToString();
}

static void Step(Object^, Object^)
{
    auto view = ApplicationView::GetForCurrentView();

    Log(L"titlebar step " + step.ToString() + L": " + State());
    switch (step++)
    {
    case 0: Log(L"titlebar restore"); bar->ExtendViewIntoTitleBar = false; Log(L"titlebar now " + State()); break;
    case 1: Log(L"titlebar extend"); bar->ExtendViewIntoTitleBar = true; Log(L"titlebar now " + State()); break;
    case 2: Log(L"titlebar extend again"); bar->ExtendViewIntoTitleBar = true; Log(L"titlebar now " + State()); break;
    case 3: Log(L"titlebar resize 700x500 " + YesNo(view->TryResizeView(Size(700, 500)))); break;
    case 4: Log(L"titlebar full screen " + YesNo(view->TryEnterFullScreenMode())); break;
    case 5: Log(L"titlebar leave full screen"); view->ExitFullScreenMode(); break;
    case 6: Log(L"titlebar no element"); Window::Current->SetTitleBar(nullptr); break;
    case 7:
        timer->Stop();
        Log(L"titlebar exit");
        CoreApplication::Exit();
        break;
    }
}

static Controls::Border^ target;
static Controls::ToolTip^ tip;
static Controls::Primitives::Popup^ popup;

static String^ FullState()
{
    auto view = ApplicationView::GetForCurrentView();
#pragma warning(suppress: 4973 4996)
    return L"mode " + YesNo(view->IsFullScreenMode) + L", full " + YesNo(view->IsFullScreen) + L", " + State();
}

static void FullStep(Object^, Object^)
{
    auto view = ApplicationView::GetForCurrentView();

    Log(L"titlebar full step " + step.ToString() + L": " + FullState());
    switch (step++)
    {
    case 0: case 7: Log(L"titlebar full leave"); view->ExitFullScreenMode(); Log(L"titlebar full now " + FullState()); break;
    case 1: case 2: Log(L"titlebar full enter " + YesNo(view->TryEnterFullScreenMode())); Log(L"titlebar full now " + FullState()); break;
    case 3: Log(L"titlebar full pointer"); break;   /* time for the pointer at the top edge */
    case 4: Log(L"titlebar full resize 600x400 " + YesNo(view->TryResizeView(Size(600, 400)))); Log(L"titlebar full now " + FullState()); break;
    case 5: case 9: Log(L"titlebar full restore"); bar->ExtendViewIntoTitleBar = false; break;
    case 6: case 12: Log(L"titlebar full extend"); bar->ExtendViewIntoTitleBar = true; break;
    case 8: Log(L"titlebar full leave again"); view->ExitFullScreenMode(); Log(L"titlebar full now " + FullState()); break;
    case 10: Log(L"titlebar full enter " + YesNo(view->TryEnterFullScreenMode())); break;
    case 11: Log(L"titlebar full leave"); view->ExitFullScreenMode(); break;
    case 13: Log(L"titlebar full tooltip"); tip->IsOpen = true; break;
    case 14: Log(L"titlebar full popup"); tip->IsOpen = false; popup->IsOpen = true; break;
    case 15:
        timer->Stop();
        Log(L"titlebar exit");
        CoreApplication::Exit();
        break;
    }
}

/* a tooltip above an element below the caption buttons, and a popup over half of them */
static void AddOverlays()
{
    auto buttons = ApplicationView::GetForCurrentView()->TitleBar;
    buttons->ButtonBackgroundColor = Windows::UI::Colors::Transparent;
    buttons->ButtonInactiveBackgroundColor = Windows::UI::Colors::Transparent;

    target = ref new Controls::Border();
    target->Width = 120;
    target->Height = 30;
    target->Margin = Thickness(0, 34, 4, 0);
    target->HorizontalAlignment = HorizontalAlignment::Right;
    target->VerticalAlignment = VerticalAlignment::Top;
    target->Background = ref new Media::SolidColorBrush(Windows::UI::Colors::DarkOrange);
    root->Children->Append(target);
    tip = ref new Controls::ToolTip();
    tip->Content = L"A tooltip over the buttons";
    tip->Placement = Controls::Primitives::PlacementMode::Top;
    Controls::ToolTipService::SetToolTip(target, tip);

    auto fill = ref new Controls::Border();
    fill->Width = 100;
    fill->Height = 60;
    fill->Background = ref new Media::SolidColorBrush(Windows::UI::Colors::Gold);
    popup = ref new Controls::Primitives::Popup();
    popup->Child = fill;
    popup->HorizontalAlignment = HorizontalAlignment::Right;
    popup->VerticalAlignment = VerticalAlignment::Top;
    popup->HorizontalOffset = -100;
    root->Children->Append(popup);
}

static bool HasFile(String^ name)
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\" + name;
    return GetFileAttributesW(path->Data()) != INVALID_FILE_ATTRIBUTES;
}

bool XamlProbe::RunTitleBarSession()
{
    bool full = HasFile(L"fullscreen.txt");
    if (!full && !HasFile(L"titlebar.txt")) return false;

    bar = CoreApplication::GetCurrentView()->TitleBar;
    bar->LayoutMetricsChanged += ref new TypedEventHandler<CoreApplicationViewTitleBar^, Object^>(
        [](CoreApplicationViewTitleBar^, Object^ args) { Log(L"titlebar metrics changed, args " + (args ? L"set" : L"null") + L": " + State()); });
    bar->IsVisibleChanged += ref new TypedEventHandler<CoreApplicationViewTitleBar^, Object^>(
        [](CoreApplicationViewTitleBar^, Object^ args) { Log(L"titlebar visible changed, args " + (args ? L"set" : L"null") + L": " + State()); });
    Window::Current->SizeChanged += ref new WindowSizeChangedEventHandler(
        [](Object^, Windows::UI::Core::WindowSizeChangedEventArgs^ e) { Log(L"titlebar size changed " + e->Size.Width.ToString() + L"x" + e->Size.Height.ToString()); });

    root = ref new Controls::Grid();
    root->Background = ref new Media::SolidColorBrush(Windows::UI::Colors::SteelBlue);
    strip = ref new Controls::Border();
    strip->Height = 32;
    strip->Width = 300;
    strip->HorizontalAlignment = HorizontalAlignment::Left;
    strip->VerticalAlignment = VerticalAlignment::Top;
    strip->Background = ref new Media::SolidColorBrush(Windows::UI::Colors::DarkOrange);
    root->Children->Append(strip);

    bar->ExtendViewIntoTitleBar = true;
    Window::Current->SetTitleBar(strip);
    Window::Current->Content = root;
    if (full) AddOverlays();
    Log(L"titlebar before activate: " + State());
    if (full) { Log(L"titlebar full enter " + YesNo(ApplicationView::GetForCurrentView()->TryEnterFullScreenMode())); Log(L"titlebar full now " + FullState()); }
    Window::Current->Activate();
    Log(L"titlebar after activate: " + State());

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 25000000;
    timer->Interval = span;
    timer->Tick += full ? ref new EventHandler<Object^>(&FullStep) : ref new EventHandler<Object^>(&Step);
    timer->Start();
    return true;
}
