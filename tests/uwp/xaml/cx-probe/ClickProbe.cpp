// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\clicks.txt: how long a click takes in a ListView of 5000 strings with Extended selection. The clicks are
// made from outside (xdotool, a person), beside the rows' text as well as on it; the probe ends after five, or after 60 seconds. Times count from the press. Compare
// builds on one machine, not machines.
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Input;

static ListView^ view;
static DispatcherTimer^ timer;
static int clicks, changes;
static LARGE_INTEGER pressed, changed;

static String^ Since(const LARGE_INTEGER &to)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return ((int)((to.QuadPart - pressed.QuadPart) * 1000 / f.QuadPart)).ToString() + L" ms";
}

static void End()
{
    timer->Stop();
    Log(L"clicks exit");
    Application::Current->Exit();
}

/* the text of a row: the first TextBlock with it */
static TextBlock^ TextOf(DependencyObject^ o, String^ text)
{
    auto block = dynamic_cast<TextBlock^>(o);
    if (block && block->Text == text) return block;
    for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        if (auto found = TextOf(Media::VisualTreeHelper::GetChild(o, i), text)) return found;
    return nullptr;
}

static void LogRow(int index)
{
    auto row = dynamic_cast<ListViewItem^>(view->ContainerFromIndex(index));
    if (!row) { Log(L"clicks row " + index.ToString() + L": none"); return; }
    auto at = row->TransformToVisual(view)->TransformPoint(Point(0, 0));
    auto text = TextOf(row, L"row " + index.ToString());
    auto in = text ? text->TransformToVisual(row)->TransformPoint(Point(0, 0)) : Point(-1, -1);
    Log(L"clicks row " + index.ToString() + L" at " + ((int)at.X).ToString() + L"," + ((int)at.Y).ToString() + L" size " + ((int)row->ActualWidth).ToString() + L"x" +
        ((int)row->ActualHeight).ToString() + L", its text starts " + ((int)in.X).ToString() + L" in");
}

bool XamlProbe::RunClickSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\clicks.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;

    auto items = ref new Platform::Collections::Vector<Object^>();
    for (int i = 0; i < 5000; i++) items->Append(L"row " + i.ToString());
    view = ref new ListView();
    view->Width = 300;
    view->Height = 500;
    view->HorizontalAlignment = HorizontalAlignment::Left;
    view->VerticalAlignment = VerticalAlignment::Top;
    view->SelectionMode = ListViewSelectionMode::Extended;
    view->ItemsSource = items;
    view->SelectionChanged += ref new SelectionChangedEventHandler([](Object^, SelectionChangedEventArgs^)
    {
        changes++;
        QueryPerformanceCounter(&changed);
    });
    view->AddHandler(UIElement::PointerPressedEvent, ref new PointerEventHandler([](Object^, PointerRoutedEventArgs^)
    {
        changes = 0;
        QueryPerformanceCounter(&pressed);
    }), true);
    view->AddHandler(UIElement::PointerReleasedEvent, ref new PointerEventHandler([](Object^, PointerRoutedEventArgs^)
    {
        /* after everything the click queued */
        view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            Log(L"clicks " + (++clicks).ToString() + L": " + changes.ToString() + L" changes, " + view->SelectedItems->Size.ToString() +
                L" selected from row " + view->SelectedIndex.ToString() + L", last change after " + (changes ? Since(changed) : L"none") + L", idle after " + Since(now));
            if (clicks == 5) End();
        }));
    }), true);
    auto root = ref new Grid();
    root->Children->Append(view);
    /* what the pointer does to the rows of a read-only list (x 320) and of one that only takes clicks (x 560): seen in pictures */
    for (int i = 0; i < 2; i++)
    {
        auto other = ref new ListView();
        other->Width = 220;
        other->Margin = Thickness(320 + 240 * i, 0, 0, 0);
        other->HorizontalAlignment = HorizontalAlignment::Left;
        other->VerticalAlignment = VerticalAlignment::Top;
        other->SelectionMode = ListViewSelectionMode::None;
        other->IsItemClickEnabled = i == 1;
        for (int k = 0; k < 4; k++) other->Items->Append((i ? L"clicks " : L"read-only ") + k.ToString());
        root->Children->Append(other);
    }
    Window::Current->Content = root;
    Window::Current->Activate();

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 600000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^) { End(); });
    timer->Start();
    view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
    {
        view->UpdateLayout();
        for (int i = 0; i < 3; i++) LogRow(i);
        Log(L"clicks ready");
    }));
    return true;
}
