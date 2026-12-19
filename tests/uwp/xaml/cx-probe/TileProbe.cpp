// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\tiles.txt: the tiles of a GridView, seen in pictures taken from outside while the pointer and the keyboard
// act on them. Three views of four tiles: texts, grey squares of 100x100, and the squares with a multiple selection. Logs
// the place of each tile and every change of the selection and the focus; Escape ends it, or 90 seconds.
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Input;

static Platform::Array<GridView^>^ views;
static DispatcherTimer^ timer;

static void End()
{
    timer->Stop();
    Log(L"tiles exit");
    Application::Current->Exit();
}

static GridView^ Tiles(int which)
{
    auto view = ref new GridView();
    view->Name = which == 0 ? L"texts" : which == 1 ? L"squares" : L"several";
    view->Width = 560;
    view->Height = 130;
    view->Margin = Thickness(20, 20 + 140 * which, 0, 0);
    view->HorizontalAlignment = HorizontalAlignment::Left;
    view->VerticalAlignment = VerticalAlignment::Top;
    view->SelectionMode = which == 2 ? ListViewSelectionMode::Multiple : ListViewSelectionMode::Single;
    for (int i = 0; i < 4; i++)
    {
        if (!which) { view->Items->Append(L"text tile " + i.ToString()); continue; }
        auto square = ref new Border();
        square->Width = 100;
        square->Height = 100;
        square->Background = ref new Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(255, 128, 128, 128));
        view->Items->Append(square);
    }
    view->SelectionChanged += ref new SelectionChangedEventHandler([](Object^ sender, SelectionChangedEventArgs^)
    {
        auto v = safe_cast<GridView^>(sender);
        Log(L"tiles " + v->Name + L" selected " + v->SelectedIndex.ToString() + L" of " + v->SelectedItems->Size.ToString());
    });
    view->GotFocus += ref new RoutedEventHandler([](Object^ sender, RoutedEventArgs^ e)
    {
        auto v = safe_cast<GridView^>(sender);
        auto tile = dynamic_cast<GridViewItem^>(e->OriginalSource);
        auto state = tile ? tile->FocusState : FocusState::Unfocused;
        Log(L"tiles " + v->Name + L" focus " + (tile ? v->IndexFromContainer(tile).ToString() : L"elsewhere") +
            (state == FocusState::Keyboard ? L" by keyboard" : state == FocusState::Pointer ? L" by pointer" : state == FocusState::Programmatic ? L" by code" : L""));
    });
    return view;
}

bool XamlProbe::RunTileSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\tiles.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;

    auto root = ref new Grid();
    views = ref new Platform::Array<GridView^>(3);
    for (int i = 0; i < 3; i++) root->Children->Append(views[i] = Tiles(i));
    /* a plain button after the tiles, away from them: its focus rectangle after a tile's (its own 2 px and 1 px) */
    auto after = ref new Button();
    after->Name = L"after";
    after->Content = L"after the tiles";
    after->HorizontalAlignment = HorizontalAlignment::Left;
    after->VerticalAlignment = VerticalAlignment::Bottom;
    after->Margin = Thickness(20);
    root->Children->Append(after);
    Window::Current->Content = root;
    Window::Current->CoreWindow->KeyUp += ref new TypedEventHandler<Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^>(
        [](Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^ e) { if (e->VirtualKey == Windows::System::VirtualKey::Escape) End(); });
    Window::Current->Activate();

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 900000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^) { End(); });
    timer->Start();
    root->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([root]
    {
        root->UpdateLayout();
        for (auto view : views)
            for (int i = 0; i < 4; i++)
            {
                auto tile = dynamic_cast<GridViewItem^>(view->ContainerFromIndex(i));
                if (!tile) { Log(L"tiles " + view->Name + L" " + i.ToString() + L": none"); continue; }
                auto at = tile->TransformToVisual(root)->TransformPoint(Point(0, 0));
                Log(L"tiles " + view->Name + L" " + i.ToString() + L" at " + ((int)at.X).ToString() + L"," + ((int)at.Y).ToString() + L" size " +
                    ((int)tile->ActualWidth).ToString() + L"x" + ((int)tile->ActualHeight).ToString());
            }
        Log(L"tiles ready");
    }));
    return true;
}
