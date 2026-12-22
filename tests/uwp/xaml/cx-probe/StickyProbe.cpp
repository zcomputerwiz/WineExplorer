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
    else if (!there(L"groupsticky")) return false;

    auto groups = ref new Vector<Object^>();
    groups->Append(Group(L"a", 6));
    groups->Append(Group(L"b", 6));
    groups->Append(Group(L"c", 0));
    groups->Append(Group(L"d", 6));
    groups->Append(Group(L"e", 6));
    groups->Append(Group(L"f", 6));
    auto source = ref new Data::CollectionViewSource();
    source->IsSourceGrouped = true;
    source->ItemsPath = ref new PropertyPath(L"Items");
    source->Source = groups;

    auto style = ref new GroupStyle();
    style->HeaderTemplate = safe_cast<DataTemplate^>(Markup::XamlReader::Load(
        L"<DataTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\"><TextBlock Text=\"{Binding Title}\" /></DataTemplate>"));
    list = ref new ListView();
    list->Width = 300;
    list->Height = 300;
    list->HorizontalAlignment = HorizontalAlignment::Left;
    list->VerticalAlignment = VerticalAlignment::Top;
    list->GroupStyle->Append(style);
    list->ItemsSource = source->View;
    auto root = ref new Grid();
    root->Children->Append(list);
    Window::Current->Content = root;
    Window::Current->Activate();

    list->Loaded += ref new RoutedEventHandler([](Object^, RoutedEventArgs^)
    {
        timer = ref new DispatcherTimer();
        TimeSpan span;
        auto keys = session != L"groupsticky";
        span.Duration = keys ? 1000000 : 10000000;
        timer->Interval = span;
        timer->Tick += ref new EventHandler<Object^>([keys](Object^, Object^) { if (keys) WatchKeys(); else Step(); });
        timer->Start();
    });
    return true;
}
