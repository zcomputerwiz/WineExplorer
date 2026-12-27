// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
/* With LocalState\layers.txt: who gets a press in the extended title bar where something lies over, under or in the element
 * given to Window.SetTitleBar. Nine places, 60 apart from 22 (left of the caption buttons), all at 20 from the top; three passes: the element is a panel
 * with a colour, a rectangle with a transparent one, a rectangle without a fill. The presses come from outside
 * (winrec-guest.ps1), then one on "Next" (at 60,130) for the next pass. "layers pressed" names each element that saw a press,
 * the innermost first; a place without such a line belongs to the title bar. */
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Input;

static Grid^ root;
static int pass;

static Media::Brush^ Colour(Windows::UI::Color c) { return ref new Media::SolidColorBrush(c); }

static void Watch(UIElement^ e, String^ name)
{
    e->AddHandler(UIElement::PointerPressedEvent, ref new PointerEventHandler([name](Object^, PointerRoutedEventArgs^ args)
    {
        auto at = args->GetCurrentPoint(nullptr)->Position;
        Log(L"layers pressed " + name + L" at " + ((int)at.X).ToString() + L"," + ((int)at.Y).ToString());
    }), true);
}

/* at place i, 45 wide and 30 high */
static void Place(FrameworkElement^ e, int i, String^ name, Panel^ parent)
{
    e->HorizontalAlignment = HorizontalAlignment::Left;
    e->VerticalAlignment = VerticalAlignment::Top;
    e->Margin = Thickness(i * 60, 5, 0, 0);
    e->Width = 45;
    e->Height = 30;
    Watch(e, name);
    parent->Children->Append(e);
}

static Border^ Area(Windows::UI::Color c)
{
    auto b = ref new Border();
    b->Background = Colour(c);
    return b;
}

static void Pass()
{
    root->Children->Clear();

    auto below = ref new Button();
    Place(below, 2, L"a button under it", root);

    FrameworkElement^ bar;
    if (pass == 0)
    {
        auto panel = ref new Grid();
        panel->Background = Colour(Windows::UI::Colors::DarkOrange);
        panel->Opacity = 0.7;
        auto inside = ref new Button();
        Place(inside, 6, L"a button in it", panel);
        bar = panel;
    }
    else
    {
        auto shape = ref new Shapes::Rectangle();
        if (pass == 1) shape->Fill = Colour(Windows::UI::Colors::Transparent);
        bar = shape;
    }
    bar->Height = 40;
    bar->VerticalAlignment = VerticalAlignment::Top;
    Watch(bar, L"the title bar element");
    root->Children->Append(bar);

    Place(ref new Button(), 1, L"a button over it", root);
    Place(Area(Windows::UI::Colors::Green), 3, L"a border over it", root);
    auto text = ref new TextBlock();
    text->Text = L"MMMMMMM";
    text->FontSize = 24;
    Place(text, 4, L"a text over it", root);
    auto blind = Area(Windows::UI::Colors::Red);
    blind->IsHitTestVisible = false;
    Place(blind, 5, L"a border without hit test over it", root);
    auto disabled = ref new Button();
    disabled->IsEnabled = false;
    Place(disabled, 7, L"a disabled button over it", root);
    Place(ref new Grid(), 8, L"a panel without a colour over it", root);

    auto next = ref new Button();
    next->Content = L"Next";
    next->Margin = Thickness(20, 110, 0, 0);
    next->HorizontalAlignment = HorizontalAlignment::Left;
    next->VerticalAlignment = VerticalAlignment::Top;
    next->Width = 80;
    next->Height = 40;
    next->Click += ref new RoutedEventHandler([](Object^, RoutedEventArgs^)
    {
        if (++pass < 3) { Pass(); return; }
        Log(L"layers exit");
        Application::Current->Exit();
    });
    root->Children->Append(next);

    Window::Current->SetTitleBar(bar);
    auto wait = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 10000000;
    wait->Interval = span;
    wait->Tick += ref new EventHandler<Object^>([wait](Object^, Object^)
    {
        wait->Stop();
        auto b = Window::Current->Bounds;
        Log(L"layers pass " + pass.ToString() + L" ready at screen " + ((int)b.X).ToString() + L"," + ((int)b.Y).ToString());
    });
    wait->Start();
}

bool XamlProbe::RunLayersSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\layers.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;

    root = ref new Grid();
    root->Background = Colour(Windows::UI::Colors::SteelBlue);
    Watch(root, L"the page");
    Windows::ApplicationModel::Core::CoreApplication::GetCurrentView()->TitleBar->ExtendViewIntoTitleBar = true;
    Window::Current->Content = root;
    Pass();
    Window::Current->Activate();
    return true;
}
