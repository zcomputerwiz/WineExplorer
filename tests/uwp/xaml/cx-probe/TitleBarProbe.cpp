// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
/* The extended title bar, as a session of its own: run instead of the pages when LocalState\titlebar.txt exists (the
 * pages' expected lines depend on the standard title bar). The view is extended before it is shown, as the Calculator
 * does, then restored, extended again, resized and made full screen; every LayoutMetricsChanged and IsVisibleChanged is
 * logged where it comes, and the metrics, the window's bounds and the content's size after each step. */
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

bool XamlProbe::RunTitleBarSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\titlebar.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;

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
    Log(L"titlebar before activate: " + State());
    Window::Current->Activate();
    Log(L"titlebar after activate: " + State());

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 25000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>(&Step);
    timer->Start();
    return true;
}
