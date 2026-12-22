// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\groupsticky.txt: the group headers of a scrolled list (BXAML-19). A ListView of six groups, the third
// one empty, is scrolled to a row of offsets, then items are brought into view; first with the ItemsStackPanel's own
// AreStickyGroupHeadersEnabled, then with it off. Each step logs the offset, and for every text on the list its place on
// it: headers in brackets, with the height of their container. A header above the list's top edge is logged too. Some
// steps wait longer ("picture ready"), for a picture from outside.
// With groupstickykeys.txt, groupstickyup.txt or groupstickydown.txt: the same list and the keyboard (sent from outside at
// "input ready"): the arrow keys and Tab from the focus the application starts with; Up from a row in the second group, the
// list scrolled so that rows of the first are under its header; Down from it over the empty group, and back. Logs the focused element and the offset whenever they have changed.
// With groupstickyfocus.txt a header has the focus while its group scrolls away and back and groups are inserted and
// removed; with groupstickybutton.txt a button in the header has it; with groupstickywheel.txt and groupstickydrag.txt the wheel and a drag come from outside ("wheel ready", "drag
// ready").
#include "pch.h"
#include <vector>
#include <algorithm>
#include "GroupsPage.xaml.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Platform::Collections;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;
using namespace Windows::UI::Xaml::Media;

static ListView^ list;
static DispatcherTimer^ timer;
static int step, pass;
static bool acted;

static const int offsets[] = { 0, 15, 45, 150, 210, 225, 240, 255, 270, 285, 300, 330, 500, 540, 560, 580, 600, 640, 5000, 560, 225, 0 };
static const int OFFSETS = ARRAYSIZE(offsets);
static const int STEPS = OFFSETS + 6;

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(VisualTreeHelper::GetChild(o, i));
    return found;
}

static void Texts(DependencyObject^ o, ListViewHeaderItem^ header, std::vector<std::pair<double, String^>>& found)
{
    auto element = dynamic_cast<UIElement^>(o);
    if (element && (element->Visibility != Visibility::Visible || element->Opacity == 0)) return;
    if (auto h = dynamic_cast<ListViewHeaderItem^>(o)) header = h;
    auto text = dynamic_cast<TextBlock^>(o);
    if (text && text->ActualHeight > 0 && text->Text->Length())
    {
        auto y = text->TransformToVisual(list)->TransformPoint(Point(0, 0)).Y;
        if (y > -100 && y < list->ActualHeight && (header || y + text->ActualHeight > 0))
        {
            String^ s = header ? L"[" + text->Text + L"]" : text->Text;
            if (header)
            {
                auto top = header->TransformToVisual(list)->TransformPoint(Point(0, 0)).Y;
                s += L"@" + ((int)floor(top + 0.5)).ToString() + L"+" + ((int)floor(header->ActualHeight + 0.5)).ToString();
            }
            else s += L"@" + ((int)floor(y + 0.5)).ToString();
            found.push_back({ y, s });
        }
    }
    for (int i = 0; i < VisualTreeHelper::GetChildrenCount(o); i++) Texts(VisualTreeHelper::GetChild(o, i), header, found);
}

static String^ State()
{
    std::vector<std::pair<double, String^>> found;
    Texts(list, nullptr, found);
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    auto scroll = Scroller(list);
    String^ s = scroll ? L"offset " + ((int)scroll->VerticalOffset).ToString() + L" of " + ((int)scroll->ScrollableHeight).ToString() : L"no scroller";
    if (auto panel = dynamic_cast<ItemsStackPanel^>(list->ItemsPanelRoot))
        s += L", visible " + panel->FirstVisibleIndex.ToString() + L" to " + panel->LastVisibleIndex.ToString() +
            (panel->AreStickyGroupHeadersEnabled ? L", sticky" : L", not sticky");
    s += L", shows";
    for (auto& f : found) s += L" " + f.second;
    return s;
}

static void IntoView(int index, ScrollIntoViewAlignment how) { list->ScrollIntoView(list->Items->GetAt(index), how); }

/* one step in two ticks: the action, then the log of what it led to; a longer wait for the pictures */
static void Step()
{
    if (!acted)
    {
        if (step >= STEPS)
        {
            if (++pass > 1)
            {
                timer->Stop();
                Log(L"groupsticky exit");
                Application::Current->Exit();
                return;
            }
            step = 0;
            if (auto panel = dynamic_cast<ItemsStackPanel^>(list->ItemsPanelRoot)) panel->AreStickyGroupHeadersEnabled = false;
        }
        String^ what;
        if (step < OFFSETS)
        {
            what = L"scroll to " + offsets[step].ToString();
            if (auto scroll = Scroller(list)) scroll->ChangeView(nullptr, (double)offsets[step], nullptr, true);
        }
        else switch (step - OFFSETS)
        {
        case 0: what = L"item 20 into view"; IntoView(20, ScrollIntoViewAlignment::Default); break;
        case 1: what = L"item 8 into view, from below"; IntoView(8, ScrollIntoViewAlignment::Default); break;
        case 2: what = L"item 14 leading"; IntoView(14, ScrollIntoViewAlignment::Leading); break;
        case 3: what = L"item 6 leading, the first of its group"; IntoView(6, ScrollIntoViewAlignment::Leading); break;
        case 4: what = L"item 29 into view, the last"; IntoView(29, ScrollIntoViewAlignment::Default); break;
        case 5: what = L"item 0 into view"; IntoView(0, ScrollIntoViewAlignment::Default); break;
        }
        Log(L"groupsticky == " + what);
        acted = true;
        auto picture = !pass && step < OFFSETS && (offsets[step] == 45 || offsets[step] == 225 || offsets[step] == 270);
        if (picture) Log(L"groupsticky picture ready " + offsets[step].ToString());
        TimeSpan span;
        span.Duration = picture ? 30000000 : 2500000;
        timer->Interval = span;
        return;
    }
    Log(L"groupsticky " + State());
    acted = false;
    step++;
    TimeSpan span;
    span.Duration = 1000000;
    timer->Interval = span;
}

/* groupstickykeys, groupstickyup: the focused element and the offset, each time one of them changes */
static String^ session = L"groupsticky";
static String^ seen;
static int ticks, quiet;

static String^ Focused()
{
    auto o = Input::FocusManager::GetFocusedElement();
    if (!o) return L"nothing";
    String^ s;
    if (auto header = dynamic_cast<ListViewHeaderItem^>(o))
    {
        auto g = dynamic_cast<ProbeGroup^>(header->Content);
        s = L"header [" + (g ? g->Title : L"?") + L"]";
    }
    else if (auto item = dynamic_cast<ListViewItem^>(o))
    {
        auto index = list->IndexFromContainer(item);
        s = L"item " + index.ToString();
        if (auto text = index >= 0 ? dynamic_cast<String^>(list->Items->GetAt(index)) : nullptr) s += L" " + text;
        auto y = item->TransformToVisual(list)->TransformPoint(Point(0, 0)).Y;
        s += L" at " + ((int)floor(y + 0.5)).ToString();
    }
    else s = o->GetType()->FullName;
    if (auto control = dynamic_cast<Control^>(o))
        s += control->FocusState == FocusState::Keyboard ? L" by keyboard" : control->FocusState == FocusState::Pointer ? L" by pointer" :
            control->FocusState == FocusState::Programmatic ? L" programmatic" : L" unfocused";
    return s;
}

static void WatchKeys()
{
    auto scroll = Scroller(list);
    auto now = Focused() + L", offset " + (scroll ? ((int)scroll->VerticalOffset).ToString() : L"?") + L", selected " + list->SelectedIndex.ToString();
    if (!seen || now != seen)
    {
        /* settled for one more tick, so that a scroll under way is one line */
        if (++quiet > 3 || !seen) { Log(session + L" " + now); seen = now; quiet = 0; }
    }
    else quiet = 0;
    ticks++;
    auto placed = session != L"groupstickykeys";
    if (ticks == 10 && placed && scroll) scroll->ChangeView(nullptr, 240.0, nullptr, true);
    if (ticks == 20 && placed)
        if (auto item = dynamic_cast<Control^>(list->ContainerFromIndex(10))) item->Focus(FocusState::Keyboard);
    if (ticks == 30)
        Log(session + (session == L"groupstickyup" ? L" input ready: Up Up Up Up Up Up Up Up" :
                       session == L"groupstickydown" ? L" input ready: Down Down Down Down Down Up Up Up Up" :
                       L" input ready: Down Down Up Up Up Tab shift+Tab"));
    if (ticks == 200)
    {
        timer->Stop();
        Log(session + L" exit");
        Application::Current->Exit();
    }
}

/* the header of a group in the tree, or null */
static ListViewHeaderItem^ Header(DependencyObject^ o, String^ title)
{
    if (auto header = dynamic_cast<ListViewHeaderItem^>(o))
    {
        auto g = dynamic_cast<ProbeGroup^>(header->Content);
        return g && g->Title == title ? header : nullptr;
    }
    for (int i = 0; i < VisualTreeHelper::GetChildrenCount(o); i++)
        if (auto found = Header(VisualTreeHelper::GetChild(o, i), title)) return found;
    return nullptr;
}

/* every child of the items panel: its item's index, text, place on the panel and size; not compared with Windows, which
 * keeps other containers */
static void Children()
{
    String^ s = L"children";
    auto panel = list->ItemsPanelRoot;
    for (int i = 0; i < VisualTreeHelper::GetChildrenCount(panel); i++)
    {
        auto child = dynamic_cast<ContentControl^>(VisualTreeHelper::GetChild(panel, i));
        if (!child) { s += L" ?"; continue; }
        auto text = dynamic_cast<String^>(child->Content);
        auto g = dynamic_cast<ProbeGroup^>(child->Content);
        auto y = child->TransformToVisual(panel)->TransformPoint(Point(0, 0)).Y;
        s += L" " + (text ? text : g ? L"[" + g->Title + L"]" : L"none") + (g ? L"" : L"#" + list->IndexFromContainer(child).ToString()) + L"@" +
            ((int)floor(y + 0.5)).ToString() + L"+" + ((int)floor(child->ActualHeight + 0.5)).ToString() + (child->Visibility == Visibility::Visible ? L"" : L" hidden");
    }
    Log(s);
}

static Vector<Object^>^ all;
static Object^ Group(String^ name, int count);

/* groupstickybutton: a button in the header has the focus while its group scrolls away and back */
static Button^ InHeader(DependencyObject^ o)
{
    if (auto button = dynamic_cast<Button^>(o)) return button;
    for (int i = 0; i < VisualTreeHelper::GetChildrenCount(o); i++)
        if (auto found = InHeader(VisualTreeHelper::GetChild(o, i))) return found;
    return nullptr;
}

/* VisualTreeHelper::FindElementsInHostCoordinates: the names it gives for a point and for a rectangle, in its order. The
 * tree, right of the list: a panel without background, in it a square with a smaller one in it, an empty panel without
 * background over both, a square that is not hit test visible, and a small square raised by its ZIndex. */
static Grid^ hitTree;

static Border^ Square(String^ name, double size, int z, bool visible)
{
    auto b = ref new Border();
    b->Name = name;
    b->Width = size;
    b->Height = size;
    b->HorizontalAlignment = HorizontalAlignment::Left;
    b->VerticalAlignment = VerticalAlignment::Top;
    b->Background = ref new SolidColorBrush(Windows::UI::Colors::LightGray);
    b->IsHitTestVisible = visible;
    Canvas::SetZIndex(b, z);
    return b;
}

static Grid^ HitTree()
{
    hitTree = ref new Grid();
    hitTree->Name = L"root";
    hitTree->Width = 200;
    hitTree->Height = 200;
    hitTree->Margin = Thickness(320, 0, 0, 0);
    hitTree->HorizontalAlignment = HorizontalAlignment::Left;
    hitTree->VerticalAlignment = VerticalAlignment::Top;
    hitTree->Children->Append(Square(L"raised", 20, 1, true));
    auto back = Square(L"back", 100, 0, true);
    back->Child = Square(L"inner", 50, 0, true);
    hitTree->Children->Append(back);
    auto empty = ref new Grid();
    empty->Name = L"empty";
    hitTree->Children->Append(empty);
    hitTree->Children->Append(Square(L"untouchable", 100, 0, false));
    return hitTree;
}

/* the second tree, 200 px further right: a square turned by 45 degrees, one with a Clip, one whose Clip has a transform */
static Grid^ hitTree2;

static Grid^ HitTree2()
{
    hitTree2 = ref new Grid();
    hitTree2->Name = L"root2";
    hitTree2->Width = 200;
    hitTree2->Height = 500;
    hitTree2->Margin = Thickness(540, 0, 0, 0);
    hitTree2->HorizontalAlignment = HorizontalAlignment::Left;
    hitTree2->VerticalAlignment = VerticalAlignment::Top;
    auto turned = Square(L"turned", 100, 0, true);
    turned->Margin = Thickness(30, 30, 0, 0);
    turned->RenderTransformOrigin = Point(0.5, 0.5);
    auto turn = ref new RotateTransform();
    turn->Angle = 45;
    turned->RenderTransform = turn;
    hitTree2->Children->Append(turned);
    auto clipped = Square(L"clipped", 100, 0, true);
    clipped->Margin = Thickness(0, 200, 0, 0);
    auto clip = ref new RectangleGeometry();
    clip->Rect = Rect(0, 0, 50, 50);
    clipped->Clip = clip;
    clipped->Child = Square(L"inclipped", 100, 0, true);
    hitTree2->Children->Append(clipped);
    auto moved = Square(L"movedclip", 100, 0, true);
    moved->Margin = Thickness(0, 350, 0, 0);
    auto clip2 = ref new RectangleGeometry();
    clip2->Rect = Rect(0, 0, 30, 30);
    auto shift = ref new TranslateTransform();
    shift->X = 50;
    clip2->Transform = shift;
    moved->Clip = clip2;
    hitTree2->Children->Append(moved);
    return hitTree2;
}

static void Hits()
{
    auto names = [](Windows::Foundation::Collections::IIterable<UIElement^>^ found)
    {
        String^ s = L"";
        for (auto e : found)
        {
            auto f = dynamic_cast<FrameworkElement^>(e);
            s += L" " + (f && f->Name->Length() ? f->Name : e->GetType()->FullName);
        }
        return s->Length() ? s : ref new String(L" none");
    };
    static const float points[] = { 10, 40, 80, 150, 250 };
    for (auto p : points)
        for (int all = 0; all < 2; all++)
        {
            Point at(320 + p, p);
            String^ s;
            try { s = names(VisualTreeHelper::FindElementsInHostCoordinates(at, hitTree, all != 0)); }
            catch (Exception^ e) { s = L" error " + e->HResult.ToString(); }
            Log(L"groupstickybutton hits at " + p.ToString() + (all ? L", all:" : L":") + s);
        }
    auto one = [names](String^ what, float x, float y, UIElement^ tree, bool all)
    {
        String^ s;
        try { s = names(VisualTreeHelper::FindElementsInHostCoordinates(Point(x, y), tree, all)); }
        catch (Exception^ e) { s = L" error " + e->HResult.ToString(); }
        Log(L"groupstickybutton hits " + what + (all ? L", all:" : L":") + s);
    };
    one(L"on the turned square's middle", 540 + 80, 80, hitTree2, false);
    one(L"in its layout corner, outside the turned one", 540 + 33, 33, hitTree2, false);
    one(L"in the turned one's tip, outside its layout", 540 + 80, 15, hitTree2, false);
    one(L"in the clip", 540 + 20, 220, hitTree2, false);
    one(L"outside the clip", 540 + 80, 280, hitTree2, false);
    one(L"outside the clip", 540 + 80, 280, hitTree2, true);
    one(L"in the moved clip", 540 + 60, 360, hitTree2, false);
    one(L"where the clip would be unmoved", 540 + 10, 360, hitTree2, false);
    one(L"on a row", 50, 60, list, false);
    one(L"on a row below the viewport", 50, 330, list, false);
    one(L"on a row below the viewport", 50, 330, list, true);
    one(L"without a tree, on a square", 320 + 40, 40, nullptr, false);
    one(L"without a tree, on a square", 320 + 40, 40, nullptr, true);
    one(L"without a tree, on nothing", 320 + 40, 480, nullptr, false);
    try { Log(L"groupstickybutton hits in a rectangle:" + names(VisualTreeHelper::FindElementsInHostCoordinates(Rect(360, 40, 100, 100), hitTree, false))); }
    catch (Exception^ e) { Log(L"groupstickybutton hits in a rectangle: error " + e->HResult.ToString()); }
}

static void ButtonStep()
{
    /* not before the application has its first focus: on a loaded machine it comes late and would go to a header in view */
    if (!step && !acted && !Input::FocusManager::GetFocusedElement() && ++ticks < 40) return;
    if (!step && !acted)
    {
        Hits();
        Log(L"groupstickybutton focus at the start on " + Focused());
        Input::FocusManager::GotFocus += ref new EventHandler<Input::FocusManagerGotFocusEventArgs^>([](Object^, Input::FocusManagerGotFocusEventArgs^ e)
        {
            Log(L"trace focus now on " + (e->NewFocusedElement ? e->NewFocusedElement->GetType()->FullName : L"nothing") + L", " + Focused());
        });
    }
    static const int places[] = { 330, -1, 500, 700, 5000, 330 };
    if (acted)
    {
        auto button = dynamic_cast<Button^>(Input::FocusManager::GetFocusedElement());
        Log(L"groupstickybutton focus on " + (button ? L"button " + button->Content->ToString() : Focused()) + L", offset " +
            ((int)Scroller(list)->VerticalOffset).ToString());
        Children();
        acted = false;
        return;
    }
    if (step == ARRAYSIZE(places))
    {
        timer->Stop();
        Log(L"groupstickybutton exit");
        Application::Current->Exit();
        return;
    }
    auto place = places[step++];
    if (place < 0)
    {
        auto header = Header(list, L"b");
        auto button = header ? InHeader(header) : nullptr;
        if (button) button->Focus(FocusState::Keyboard);
        Log(button ? L"groupstickybutton == focus the button in header b" : L"groupstickybutton == no button in header b");
    }
    else
    {
        Scroller(list)->ChangeView(nullptr, (double)place, nullptr, true);
        Log(L"groupstickybutton == scroll to " + place.ToString());
    }
    acted = true;
}

/* groupstickyfocus: a header has the focus while its group scrolls away and back, and while groups come and go; then the
 * same with the header of an ordinary place */
static void FocusStep()
{
    auto scroll = Scroller(list);
    auto to = [scroll](double y) { scroll->ChangeView(nullptr, y, nullptr, true); };
    auto focus = [](String^ title) { if (auto header = Header(list, title)) header->Focus(FocusState::Keyboard); else Log(L"groupstickyfocus no header " + title); };
    if (acted)
    {
        Log(L"groupstickyfocus " + Focused() + L"; " + State());
        Children();
        acted = false;
        return;
    }
    String^ what;
    switch (step++)
    {
    case 0: what = L"scroll to 330"; to(330); break;
    case 1: what = L"focus the sticky header b"; focus(L"b"); break;
    case 2: what = L"scroll to 500, still its group"; to(500); break;
    case 3: what = L"scroll to 700, group d"; to(700); break;
    case 4: what = L"scroll to the end"; to(5000); break;
    case 5: what = L"scroll back to 330"; to(330); break;
    case 6: what = L"insert a group first"; all->InsertAt(0, Group(L"n", 3)); break;
    case 7: what = L"scroll to 330"; to(330); break;
    case 8: what = L"remove it"; all->RemoveAt(0); break;
    case 9: what = L"scroll to 330"; to(330); break;
    case 10: what = L"focus header b again"; focus(L"b"); break;
    case 11: what = L"scroll to 700"; to(700); break;
    case 12: what = L"insert a group first, b out of view"; all->InsertAt(0, Group(L"n", 3)); break;
    case 13: what = L"scroll to 0"; to(0); break;
    case 14: what = L"scroll to 330"; to(330); break;
    case 15: what = L"remove group b"; all->RemoveAt(2); break;
    case 16: what = L"scroll to 100"; to(100); break;
    default:
        timer->Stop();
        Log(L"groupstickyfocus exit");
        Application::Current->Exit();
        return;
    }
    Log(L"groupstickyfocus == " + what);
    acted = true;
}

/* groupstickywheel, groupstickydrag: the state each half second it has changed; the input comes from outside */
static void WatchInput()
{
    auto now = State();
    if (now != seen)
    {
        if (++quiet > 1 || !seen) { Log(session + L" " + now); seen = now; quiet = 0; }
    }
    else quiet = 0;
    if (++ticks == 6) Log(session + (session == L"groupstickywheel" ? L" wheel ready" : L" drag ready"));
    if (ticks == 50)
    {
        String^ order = L"";
        for (auto item : list->Items) order += L" " + item->ToString();
        Log(session + L" items" + order);
        timer->Stop();
        Log(session + L" exit");
        Application::Current->Exit();
    }
}

static Object^ Group(String^ name, int count)
{
    auto items = ref new Vector<Object^>();
    for (int i = 1; i <= count; i++) items->Append(name + i.ToString());
    auto g = ref new ProbeGroup();
    g->Title = name;
    g->Items = items;
    return g;
}

bool XamlProbe::RunStickySession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\";
    auto there = [folder](String^ name) { return GetFileAttributesW((folder + name + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES; };
    if (there(L"groupstickykeys")) session = L"groupstickykeys";
    else if (there(L"groupstickyup")) session = L"groupstickyup";
    else if (there(L"groupstickydown")) session = L"groupstickydown";
    else if (there(L"groupstickyfocus")) session = L"groupstickyfocus";
    else if (there(L"groupstickybutton")) session = L"groupstickybutton";
    else if (there(L"groupstickywheel")) session = L"groupstickywheel";
    else if (there(L"groupstickydrag")) session = L"groupstickydrag";
    else if (!there(L"groupsticky")) return false;

    auto groups = ref new Vector<Object^>();
    groups->Append(Group(L"a", 6));
    groups->Append(Group(L"b", 6));
    groups->Append(Group(L"c", 0));
    groups->Append(Group(L"d", 6));
    groups->Append(Group(L"e", 6));
    groups->Append(Group(L"f", 6));
    all = groups;
    auto source = ref new Data::CollectionViewSource();
    source->IsSourceGrouped = true;
    source->ItemsPath = ref new PropertyPath(L"Items");
    source->Source = groups;

    auto style = ref new GroupStyle();
    style->HeaderTemplate = safe_cast<DataTemplate^>(Markup::XamlReader::Load(
        session == L"groupstickybutton" ?
        L"<DataTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\"><Button Content=\"{Binding Title}\" /></DataTemplate>" :
        L"<DataTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\"><TextBlock Text=\"{Binding Title}\" /></DataTemplate>"));
    list = ref new ListView();
    list->Width = 300;
    list->Height = 300;
    list->HorizontalAlignment = HorizontalAlignment::Left;
    list->VerticalAlignment = VerticalAlignment::Top;
    list->GroupStyle->Append(style);
    if (session == L"groupstickywheel") list->Width = 600;
    if (session == L"groupstickydrag") { list->CanDragItems = true; list->CanReorderItems = true; list->AllowDrop = true; }
    list->ItemsSource = source->View;
    auto root = ref new Grid();
    root->Children->Append(list);
    if (session == L"groupstickybutton")
    {
        root->Children->Append(HitTree());
        root->Children->Append(HitTree2());
    }
    Window::Current->Content = root;
    Window::Current->Activate();

    list->Loaded += ref new RoutedEventHandler([](Object^, RoutedEventArgs^)
    {
        timer = ref new DispatcherTimer();
        TimeSpan span;
        auto other = session == L"groupstickyfocus" ? FocusStep : session == L"groupstickybutton" ? ButtonStep : session == L"groupstickywheel" || session == L"groupstickydrag" ? WatchInput :
            session == L"groupsticky" ? nullptr : WatchKeys;
        span.Duration = !other ? 10000000 : other == WatchKeys ? 1000000 : 5000000;
        timer->Interval = span;
        timer->Tick += ref new EventHandler<Object^>([other](Object^, Object^) { if (other) other(); else Step(); });
        timer->Start();
    });
    return true;
}
