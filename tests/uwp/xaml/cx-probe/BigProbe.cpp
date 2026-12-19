// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\bigtiles5000.txt or bigtiles1000.txt: a GridView of that many text tiles; with biglist5000.txt or
// biglist1000.txt the same strings in a ListView, which virtualizes, to compare on one machine. Logs the time to
// the first frame and to the first layout, then of a scroll to the end, with the number of item containers and the
// visible items the panel reports; the memory is read from outside in the pauses between the steps (6 seconds each).
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

static ListViewBase^ view;
static DispatcherTimer^ timer;
static LARGE_INTEGER started;
static int step, count;
static bool laidOut;
static EventRegistrationToken frame;
static String^ name;

static String^ Since()
{
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    return ((int)((now.QuadPart - started.QuadPart) * 1000 / f.QuadPart)).ToString() + L" ms";
}

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(Media::VisualTreeHelper::GetChild(o, i));
    return found;
}

static String^ Made()
{
    auto panel = view->ItemsPanelRoot;
    auto last = view->ContainerFromIndex(count - 1);
    String^ seen = L"";
    try
    {
        if (auto grid = dynamic_cast<ItemsWrapGrid^>(panel)) seen = L", visible " + grid->FirstVisibleIndex.ToString() + L" to " + grid->LastVisibleIndex.ToString();
        if (auto stack = dynamic_cast<ItemsStackPanel^>(panel)) seen = L", visible " + stack->FirstVisibleIndex.ToString() + L" to " + stack->LastVisibleIndex.ToString();
    }
    catch (Exception^ e)
    {
        seen = L", visible items: error " + e->HResult.ToString();
    }
    return (panel ? panel->Children->Size.ToString() : L"no panel") + L" containers, the last item " + (last ? L"has one" : L"has none") + seen;
}

static void Step(Object^, Object^)
{
    /* the scroll only once the first layout is done: the next tick */
    if (!laidOut) return;
    if (step++ == 0)
    {
        Log(name + L" == scroll to the end");
        auto scroll = Scroller(view);
        QueryPerformanceCounter(&started);
        if (scroll)
        {
            auto asked = scroll->ScrollableHeight;
            auto taken = scroll->ChangeView(nullptr, asked, nullptr, true);
            Log(name + L" asked for " + ((int)asked).ToString() + L" (extent " + ((int)scroll->ExtentHeight).ToString() + L", viewport " +
                ((int)scroll->ViewportHeight).ToString() + L"): " + (taken ? L"taken" : L"refused") + L", offset at once " + ((int)scroll->VerticalOffset).ToString());
        }
        view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([scroll]
        {
            view->UpdateLayout();
            Log(name + L" scrolled after " + Since() + L", offset " + (scroll ? ((int)scroll->VerticalOffset).ToString() + L" of " +
                ((int)scroll->ScrollableHeight).ToString() : L"no scroller") + L", " + Made());
        }));
        return;
    }
    timer->Stop();
    /* where the scroll ended, a tick later */
    if (auto scroll = Scroller(view))
        Log(name + L" a tick later: offset " + ((int)scroll->VerticalOffset).ToString() + L" of " + ((int)scroll->ScrollableHeight).ToString() +
            L" (extent " + ((int)scroll->ExtentHeight).ToString() + L"), " + Made());
    Log(name + L" exit");
    Application::Current->Exit();
}

bool XamlProbe::RunBigSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    for (auto stem : { L"bigtiles5000", L"bigtiles1000", L"biglist5000", L"biglist1000" })
        if (GetFileAttributesW((folder + L"\\" + ref new String(stem) + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES) name = ref new String(stem);
    if (!name) return false;
    bool tiles = wcsncmp(name->Data(), L"bigtiles", 8) == 0;
    count = _wtoi(name->Data() + (tiles ? 8 : 7));

    Log(name + L" == first layout of " + (tiles ? L"a GridView" : L"a ListView") + L" of " + count.ToString());
    QueryPerformanceCounter(&started);
    auto items = ref new Platform::Collections::Vector<Object^>();
    for (int i = 0; i < count; i++) items->Append((tiles ? L"tile " : L"row ") + i.ToString());
    if (tiles) view = ref new GridView(); else view = ref new ListView();
    view->Width = 600;
    view->Height = 500;
    view->HorizontalAlignment = HorizontalAlignment::Left;
    view->VerticalAlignment = VerticalAlignment::Top;
    view->ItemsSource = items;
    auto root = ref new Grid();
    root->Children->Append(view);
    Window::Current->Content = root;
    Window::Current->Activate();
    /* XamlShim may not have CompositionTarget: the session goes on without the first frame */
    try
    {
        frame = Media::CompositionTarget::Rendering += ref new EventHandler<Object^>([](Object^, Object^)
        {
            Media::CompositionTarget::Rendering -= frame;
            Log(name + L" first frame after " + Since());
        });
    }
    catch (Exception^ e)
    {
        Log(name + L" no CompositionTarget.Rendering: " + e->HResult.ToString());
    }
    view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
    {
        view->UpdateLayout();
        Log(name + L" laid out after " + Since() + L", " + Made());
        laidOut = true;
    }));

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 60000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>(&Step);
    timer->Start();
    return true;
}
