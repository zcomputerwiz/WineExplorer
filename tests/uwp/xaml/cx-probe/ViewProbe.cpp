// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\view<case>.txt: where the focus goes and which scroller moves when an element below the fold gets the
// focus by Tab or by a click (BXAML-37: ScrollViewer.BringIntoViewOnFocusChange), and where the arrow keys take the
// focus in a wrapping GridView (BXAML-34). The probe sets the start, then logs "input ready: KEYS" (the runner presses
// each key, 1.5 s apart) or "click ready at client X,Y, screen X,Y" (the runner clicks there: the client point is in
// the window's content, the screen point from Window.Bounds); each key as it goes down, every offset a scroller
// reaches with its time, the focus events, and where things are after the input and a tick later.
//   viewnested: a page ScrollViewer (400 px) with a button at the top and, 600 px down, an inner ScrollViewer (200 px,
//     BringIntoViewOnFocusChange false) whose first button gets the focus by Tab from the top button
//   viewpivot: a Pivot in a page ScrollViewer (400 px); Tab from the button at the top of its first item to one 600 px
//     below
//   viewtextboxtab, viewtextboxclick: a ScrollViewer (400 px, BringIntoViewOnFocusChange false) with a TextBox at 380
//     to 420, half below the fold, entered by Tab from the button above it or by a click on its visible half
//   viewsuggest: an AutoSuggestBox at 370 in a page ScrollViewer (400 px), partly below the fold, clicked
//   viewtiles: a GridView (600 x 400) of 60 tiles of 100 x 100; the last tile of the first row focused by keyboard,
//     then Right, Down, Left, Up
//   viewshifttab: a page ScrollViewer (400 px) with a button at the top and one 600 px below, focused by keyboard;
//     Shift+Tab back to the top button, then Shift+Tab past the first tab stop (BXAML-46)
//   viewtabhandled: as viewshifttab, with the CoreWindow's KeyDown handling Tab; Shift+Tab twice (the second past the
//     first stop), then Tab past the last. Every session logs the CoreWindow's KeyDown and the characters the
//     application receives (CharacterReceived)
//   viewtabkept: a button whose own KeyDown keeps Tab (marks it handled), focused by keyboard, then Tab. The
//     accelerator line says whether the event came handled already
#include "pch.h"
#include <vector>

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Input;

static String^ name;
static Grid^ root;
static GridView^ grid;
static DispatcherTimer^ timer;
static LARGE_INTEGER started;
static int ticks, after = -1, perRow, readyTick = -1;
static bool clickDone;
static std::vector<ScrollViewer^> scrollers;

static String^ Since()
{
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    return ((int)((now.QuadPart - started.QuadPart) * 1000 / f.QuadPart)).ToString() + L" ms";
}

/* an element by its Name, else its type; a tile by its index and place */
static String^ Describe(Object^ o)
{
    if (!o) return L"nothing";
    if (grid)
        if (auto item = dynamic_cast<Primitives::SelectorItem^>(o))
        {
            auto index = grid->IndexFromContainer(item);
            auto at = item->TransformToVisual(grid)->TransformPoint(Point(0, 0));
            return L"tile " + index.ToString() + L" at " + ((int)at.X).ToString() + L"," + ((int)at.Y).ToString();
        }
    auto element = dynamic_cast<FrameworkElement^>(o);
    if (element && element->Name && element->Name->Length()) return element->Name;
    /* a part of a named control's template (the AutoSuggestBox's TextBox): the control's name */
    for (auto p = element ? Media::VisualTreeHelper::GetParent(element) : nullptr; p; p = Media::VisualTreeHelper::GetParent(p))
    {
        auto named = dynamic_cast<FrameworkElement^>(p);
        if (named && named->Name && named->Name->Length() && named != root) return o->GetType()->FullName + L" in " + named->Name;
    }
    return o->GetType()->FullName;
}

static String^ KeyName(Windows::System::VirtualKey key)
{
    switch (key)
    {
    case Windows::System::VirtualKey::Tab: return L"Tab";
    case Windows::System::VirtualKey::Left: return L"Left";
    case Windows::System::VirtualKey::Right: return L"Right";
    case Windows::System::VirtualKey::Up: return L"Up";
    case Windows::System::VirtualKey::Down: return L"Down";
    case Windows::System::VirtualKey::Shift: return L"Shift";
    default: return L"key " + ((int)key).ToString();
    }
}

static String^ State()
{
    auto focused = FocusManager::GetFocusedElement();
    String^ s = L"focus " + Describe(focused);
    if (auto control = dynamic_cast<Control^>(focused))
        s += control->FocusState == FocusState::Keyboard ? L" by keyboard" : control->FocusState == FocusState::Pointer ? L" by pointer" :
            control->FocusState == FocusState::Programmatic ? L" programmatic" : L" unfocused";
    for (auto scroll : scrollers)
        s += L", " + scroll->Name + L" " + ((int)scroll->VerticalOffset).ToString() + L" of " + ((int)scroll->ScrollableHeight).ToString();
    return s;
}

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(Media::VisualTreeHelper::GetChild(o, i));
    return found;
}

static void Watch(ScrollViewer^ scroll, String^ label)
{
    if (!scroll) return;
    if (!scroll->Name || !scroll->Name->Length()) scroll->Name = label;
    scrollers.push_back(scroll);
    scroll->ViewChanged += ref new EventHandler<ScrollViewerViewChangedEventArgs^>([](Object^ sender, ScrollViewerViewChangedEventArgs^ e)
    {
        auto scroll = safe_cast<ScrollViewer^>(sender);
        Log(name + L" view changed at " + Since() + L": " + scroll->Name + L" " + ((int)scroll->VerticalOffset).ToString() +
            (e->IsIntermediate ? L", intermediate" : L", final"));
    });
}

static Button^ MakeButton(String^ label)
{
    auto b = ref new Button();
    b->Name = label;
    b->Content = label;
    b->Height = 40;
    b->Width = 200;
    return b;
}

static Border^ Spacer(double height)
{
    auto b = ref new Border();
    b->Height = height;
    return b;
}

/* a vertical ScrollViewer of the given height around a StackPanel */
static StackPanel^ MakePage(ScrollViewer^ scroll, String^ label, double height)
{
    scroll->Name = label;
    scroll->Height = height;
    scroll->Width = 600;
    scroll->HorizontalAlignment = HorizontalAlignment::Left;
    scroll->VerticalAlignment = VerticalAlignment::Top;
    auto panel = ref new StackPanel();
    scroll->Content = panel;
    return panel;
}

/* after the input's own handling and the layout it causes */
static void AfterInput(String^ what)
{
    root->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([what]
    {
        root->UpdateLayout();
        Log(name + L" after " + what + L": " + State());
        after = ticks;
    }));
}

static Control^ first;    /* the control focused by keyboard at the start, if any */
static String^ input;     /* "input ready: ..." or "click ready at ..." */
static bool handleTab;    /* the CoreWindow's KeyDown handles Tab (viewtabhandled) */
static FrameworkElement^ clickTarget;
static Point clickAt;     /* in clickTarget */

static void Ready()
{
    root->UpdateLayout();
    if (first) Log(name + L" focus " + first->Name + L" by keyboard: " + (first->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
    if (grid)
    {
        /* tiles per row: the containers on the first tile's line */
        auto y0 = safe_cast<UIElement^>(grid->ContainerFromIndex(0))->TransformToVisual(grid)->TransformPoint(Point(0, 0)).Y;
        perRow = 0;
        for (int i = 0; i < 60; i++)
        {
            auto c = dynamic_cast<UIElement^>(grid->ContainerFromIndex(i));
            if (!c || c->TransformToVisual(grid)->TransformPoint(Point(0, 0)).Y != y0) break;
            perRow++;
        }
        auto last = dynamic_cast<Control^>(grid->ContainerFromIndex(perRow - 1));
        Log(name + L" " + perRow.ToString() + L" tiles per row; focus tile " + (perRow - 1).ToString() + L" by keyboard: " +
            (last && last->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
    }
    root->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
    {
        root->UpdateLayout();
        Log(name + L" before the input: " + State());
        if (clickTarget)
        {
            auto client = clickTarget->TransformToVisual(nullptr)->TransformPoint(clickAt);
            auto bounds = Window::Current->Bounds;
            Log(name + L" click ready at client " + ((int)client.X).ToString() + L"," + ((int)client.Y).ToString() + L", screen " +
                ((int)(bounds.X + client.X)).ToString() + L"," + ((int)(bounds.Y + client.Y)).ToString());
        }
        else
            Log(name + L" input ready: " + input);
        readyTick = ticks;
    }));
}

/* the click's end: its release where the pointer events reach the root, else the first focus event after the cue, else
   8 s after the cue (a TextBox may take the press for itself) */
static void ClickDone(String^ how)
{
    if (!clickTarget || readyTick < 0 || clickDone) return;
    clickDone = true;
    AfterInput(how);
}

bool XamlProbe::RunViewSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    for (auto n : { L"viewnested", L"viewpivot", L"viewtextboxtab", L"viewtextboxclick", L"viewsuggest", L"viewtiles", L"viewshifttab", L"viewtabhandled", L"viewtabkept" })
        if (GetFileAttributesW((folder + L"\\" + ref new String(n) + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES) { name = ref new String(n); break; }
    if (!name) return false;
    QueryPerformanceCounter(&started);
    Log(name + L" start");

    root = ref new Grid();
    if (name == L"viewnested")
    {
        auto outer = ref new ScrollViewer();
        auto panel = MakePage(outer, L"outer", 400);
        first = MakeButton(L"top");
        panel->Children->Append(first);
        panel->Children->Append(Spacer(600));
        auto inner = ref new ScrollViewer();
        auto innerPanel = MakePage(inner, L"inner", 200);
        inner->BringIntoViewOnFocusChange = false;
        innerPanel->Children->Append(MakeButton(L"inner a"));
        innerPanel->Children->Append(Spacer(400));
        innerPanel->Children->Append(MakeButton(L"inner b"));
        panel->Children->Append(inner);
        panel->Children->Append(Spacer(400));
        root->Children->Append(outer);
        Watch(outer, L"outer");
        Watch(inner, L"inner");
        input = L"Tab";
    }
    else if (name == L"viewpivot")
    {
        auto page = ref new ScrollViewer();
        auto panel = MakePage(page, L"page", 400);
        auto pivot = ref new Pivot();
        pivot->Name = L"pivot";
        for (int k = 0; k < 2; k++)
        {
            auto item = ref new PivotItem();
            item->Header = L"part " + k.ToString();
            auto content = ref new StackPanel();
            if (k == 0)
            {
                first = MakeButton(L"top");
                content->Children->Append(first);
                content->Children->Append(Spacer(600));
                content->Children->Append(MakeButton(L"below"));
            }
            else
                content->Children->Append(MakeButton(L"other"));
            item->Content = content;
            pivot->Items->Append(item);
        }
        panel->Children->Append(pivot);
        root->Children->Append(page);
        Watch(page, L"page");
        input = L"Tab";
        /* the Pivot's own scrollers, once it is laid out */
        root->Loaded += ref new RoutedEventHandler([pivot](Object^, RoutedEventArgs^)
        {
            if (auto own = Scroller(pivot)) Watch(own, L"pivot's scroller");
        });
    }
    else if (name == L"viewshifttab" || name == L"viewtabhandled")
    {
        handleTab = name == L"viewtabhandled";
        /* BXAML-46: Shift+Tab from the button below the fold back to the one at the top, then Shift+Tab past the first
           tab stop (no previous stop: the focus leaves the content and comes back on the last stop) */
        auto page = ref new ScrollViewer();
        auto panel = MakePage(page, L"page", 400);
        panel->Children->Append(MakeButton(L"top"));
        panel->Children->Append(Spacer(600));
        first = MakeButton(L"below");
        panel->Children->Append(first);
        root->Children->Append(page);
        Watch(page, L"page");
        input = handleTab ? L"shift+Tab shift+Tab Tab" : L"shift+Tab shift+Tab";
    }
    else if (name == L"viewtabkept")
    {
        /* BXAML-46 review P2: a control in the tree keeps Tab (its KeyDown marks it handled): the focus stays */
        auto page = ref new ScrollViewer();
        auto panel = MakePage(page, L"page", 400);
        first = MakeButton(L"top");
        first->KeyDown += ref new KeyEventHandler([](Object^, KeyRoutedEventArgs^ e)
        {
            if (e->Key != Windows::System::VirtualKey::Tab) return;
            e->Handled = true;
            Log(name + L" Tab kept by the top button at " + Since() + L": " + State());
        });
        panel->Children->Append(first);
        panel->Children->Append(MakeButton(L"next"));
        root->Children->Append(page);
        Watch(page, L"page");
        input = L"Tab";
    }
    else if (name == L"viewtextboxtab" || name == L"viewtextboxclick")
    {
        auto page = ref new ScrollViewer();
        auto panel = MakePage(page, L"page", 400);
        page->BringIntoViewOnFocusChange = false;
        first = MakeButton(L"top");
        panel->Children->Append(first);
        panel->Children->Append(Spacer(340));
        auto box = ref new TextBox();
        box->Name = L"textbox";
        box->Height = 40;
        box->Width = 300;
        box->HorizontalAlignment = HorizontalAlignment::Left;
        box->Text = L"half below the fold";
        panel->Children->Append(box);
        panel->Children->Append(Spacer(400));
        root->Children->Append(page);
        Watch(page, L"page");
        if (name == L"viewtextboxclick") { clickTarget = box; clickAt = Point(60, 10); }
        else input = L"Tab";
    }
    else if (name == L"viewsuggest")
    {
        auto page = ref new ScrollViewer();
        auto panel = MakePage(page, L"page", 400);
        panel->Children->Append(Spacer(370));
        auto box = ref new AutoSuggestBox();
        box->Name = L"suggest";
        box->Width = 300;
        box->HorizontalAlignment = HorizontalAlignment::Left;
        box->PlaceholderText = L"partly below the fold";
        panel->Children->Append(box);
        panel->Children->Append(Spacer(400));
        root->Children->Append(page);
        Watch(page, L"page");
        clickTarget = box; clickAt = Point(60, 12);
    }
    else
    {
        grid = ref new GridView();
        grid->Name = L"grid";
        grid->Width = 600;
        grid->Height = 400;
        grid->HorizontalAlignment = HorizontalAlignment::Left;
        grid->VerticalAlignment = VerticalAlignment::Top;
        grid->ItemTemplate = safe_cast<DataTemplate^>(Markup::XamlReader::Load(
            L"<DataTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'><Border Width='100' Height='100'><TextBlock Text='{Binding}' /></Border></DataTemplate>"));
        auto items = ref new Platform::Collections::Vector<Object^>();
        for (int i = 0; i < 60; i++) items->Append(L"tile " + i.ToString());
        grid->ItemsSource = items;
        root->Children->Append(grid);
        input = L"Right Down Left Up";
        root->Loaded += ref new RoutedEventHandler([](Object^, RoutedEventArgs^)
        {
            Watch(Scroller(grid), L"grid's scroller");
        });
    }

    /* the focus events, from the element they come from */
    root->GotFocus += ref new RoutedEventHandler([](Object^, RoutedEventArgs^ e)
    {
        Log(name + L" event GotFocus " + Describe(e->OriginalSource) + L" at " + Since());
        ClickDone(L"the click (its first focus event)");
    });
    root->LostFocus += ref new RoutedEventHandler([](Object^, RoutedEventArgs^ e)
    {
        Log(name + L" event LostFocus " + Describe(e->OriginalSource) + L" at " + Since());
        ClickDone(L"the click (its first focus event)");
    });
    Window::Current->CoreWindow->Dispatcher->AcceleratorKeyActivated += ref new TypedEventHandler<Windows::UI::Core::CoreDispatcher^, Windows::UI::Core::AcceleratorKeyEventArgs^>(
        [](Windows::UI::Core::CoreDispatcher^, Windows::UI::Core::AcceleratorKeyEventArgs^ e)
        {
            if (e->EventType != Windows::UI::Core::CoreAcceleratorKeyEventType::KeyDown) return;
            Log(name + L" " + KeyName(e->VirtualKey) + L" goes down" + (e->Handled ? L" (handled already)" : L"") + L" at " + Since() + L": " + State());
        });
    Window::Current->CoreWindow->KeyUp += ref new TypedEventHandler<Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^>(
        [](Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^ e) { AfterInput(KeyName(e->VirtualKey)); });
    /* BXAML-46 review: which characters the application gets, and whether a Tab it handled still brings its character */
    Window::Current->CoreWindow->CharacterReceived += ref new TypedEventHandler<Windows::UI::Core::CoreWindow^, Windows::UI::Core::CharacterReceivedEventArgs^>(
        [](Windows::UI::Core::CoreWindow^, Windows::UI::Core::CharacterReceivedEventArgs^ e)
        {
            Log(name + L" character " + e->KeyCode.ToString() + L" received at " + Since() + L": " + State());
        });
    Window::Current->CoreWindow->KeyDown += ref new TypedEventHandler<Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^>(
        [](Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^ e)
        {
            bool handle = handleTab && e->VirtualKey == Windows::System::VirtualKey::Tab;
            if (handle) e->Handled = true;
            Log(name + L" KeyDown " + KeyName(e->VirtualKey) + (handle ? L", handled by the application" : L"") + L" at " + Since() + L": " + State());
        });
    root->AddHandler(UIElement::PointerPressedEvent, ref new PointerEventHandler([](Object^, PointerRoutedEventArgs^ e)
    {
        Log(name + L" pointer pressed on " + Describe(e->OriginalSource) + L" at " + Since() + L": " + State());
    }), true);
    root->AddHandler(UIElement::PointerReleasedEvent, ref new PointerEventHandler([](Object^, PointerRoutedEventArgs^) { ClickDone(L"the click"); }), true);

    Window::Current->Content = root;
    Window::Current->Activate();
    /* the start is set on the first tick, once the page and the Pivot's items are laid out (1.0.79.0 set it before the
       first layout: offsets 0 of 0, the focus refused, the click point at the TextBox's unplaced 0,0) */

    /* a tick a second: three ticks after the last input (the runner's keys come 1.5 s apart), where things are, then
       the end; at most 60 */
    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 10000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^)
    {
        ticks++;
        if (ticks == 1) Ready();
        if (readyTick >= 0 && ticks >= readyTick + 8) ClickDone(L"the click (no focus event in 8 s)");
        if ((after >= 0 && ticks >= after + 3) || ticks >= 60)
        {
            timer->Stop();
            Log(name + L" a tick later: " + State() + (after < 0 ? L" (no input came)" : L""));
            Log(name + L" exit");
            Application::Current->Exit();
        }
    });
    timer->Start();
    return true;
}
