// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\lists.txt: what a ListView keeps while its list changes: the selection, the container of an item that
// does not change, and the scroll position of a long list; then a grouped list. Each step is logged at once and again
// after the layout ("then"). At the end, a list with equal items.
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

typedef Platform::Collections::Vector<Object^> List;

static ListView^ view;
static List^ items, ^groups;
static DispatcherTimer^ timer;
static Object^ watched;             /* an item, and the container it had */
static DependencyObject^ container;
static int step;
static bool second;

static String^ Text(Object^ value) { return value ? value->ToString() : L"null"; }

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(Media::VisualTreeHelper::GetChild(o, i));
    return found;
}

/* the item at the top of the view, and how far above the edge it starts */
static String^ Top()
{
    for (unsigned i = 0; i < view->Items->Size; i++)
    {
        auto c = dynamic_cast<FrameworkElement^>(view->ContainerFromIndex(i));
        if (!c || !c->ActualHeight) continue;
        auto y = c->TransformToVisual(view)->TransformPoint(Point(0, 0)).Y;
        if (y + c->ActualHeight > 0.5) return Text(view->Items->GetAt(i)) + L" at " + ((int)y).ToString();
    }
    return L"none";
}

static void State(String^ what)
{
    auto c = view->SelectedIndex >= 0 ? dynamic_cast<ListViewItem^>(view->ContainerFromIndex(view->SelectedIndex)) : nullptr;
    auto scroll = Scroller(view);
    String^ s = L"lists " + what + L": " + view->Items->Size.ToString() + L" items, selected " + view->SelectedIndex.ToString() +
        L" " + Text(view->SelectedItem) + L" of " + view->SelectedItems->Size.ToString() +
        (c ? (c->IsSelected ? L", marked" : L", not marked") : L", no container");
    if (watched)
    {
        auto now = view->ContainerFromItem(watched);
        s += L", " + Text(watched) + (!now ? L" has no container" : now == container ? L" keeps its container" : L" has a new container");
    }
    if (view->SelectionMode == ListViewSelectionMode::Multiple)
    {
        for (unsigned i = 0; i < view->SelectedItems->Size; i++) s += (i ? L" + " : L", chosen ") + Text(view->SelectedItems->GetAt(i));
        /* each row that is marked as selected */
        s += L", marked rows";
        for (unsigned i = 0; i < view->Items->Size; i++)
        {
            auto row = dynamic_cast<ListViewItem^>(view->ContainerFromIndex(i));
            if (row && row->IsSelected) s += L" " + i.ToString();
        }
    }
    if (scroll) s += L", offset " + ((int)scroll->VerticalOffset).ToString() + L", top " + Top();
    Log(s);
}

static void Watch(Object^ item) { watched = item; container = view->ContainerFromItem(item); }

static List^ Group(String^ name)
{
    auto g = ref new List();
    for (int i = 1; i <= 3; i++) g->Append(name + i.ToString());
    return g;
}

static void Replace(List^ list, std::initializer_list<Object^> by)
{
    auto all = ref new Array<Object^>((unsigned)by.size());
    unsigned i = 0;
    for (auto item : by) all[i++] = item;
    list->ReplaceAll(all);
}

static void Choose(std::initializer_list<Object^> chosen)
{
    view->SelectedItems->Clear();
    for (auto item : chosen) view->SelectedItems->Append(item);
}

static String^ First(Windows::Foundation::Collections::IVector<Object^>^ list)
{
    return list->Size ? Text(list->GetAt(0)) + (list->Size > 1 ? L" of " + list->Size.ToString() : L"") : L"nothing";
}

static void Step(Object^, Object^)
{
    static const wchar_t *const names[] = {
        L"select index 3", L"insert before the selection", L"remove before the selection", L"insert after the selection",
        L"replace another item", L"replace the selected item", L"select index 2", L"remove the selected item", L"clear",
        L"fill with 200", L"scroll to 1000", L"insert above the view", L"remove above the view", L"append below the view",
        L"groups", L"select in the second group", L"insert in the first group", L"remove in the first group",
        L"select three", L"insert before the three", L"remove before the three", L"replace the first of the three",
        L"select the second of two equal items", L"look up the selected item", L"scroll to it", L"scroll away", L"scroll back",
        L"a new long list", L"a new shorter list", L"no list", L"a long list again",
        L"select index 40", L"scroll to 1500", L"the same list again",
        L"several: select 5, 1 and 3", L"several: remove item 1", L"several: replace item 5", L"several: insert between",
        L"several: all anew, the same", L"several: all anew, one moved", L"several: append", L"several: clear",
        L"several, neighbours: select 3 and 2", L"several, neighbours: insert before", L"several, neighbours: remove item 3",
        L"several, neighbours: select 1 and 2, remove before",
        L"several, groups: select b1, a2 and b3", L"several, groups: insert in the first group", L"several, groups: remove a2",
        L"several, groups: insert a group before", L"several, groups: the group of b anew with the same", L"several, groups: remove the group of b" };
    if (second)
    {
        second = false;
        State(L"then");
        step++;
        return;
    }
    if (step == ARRAYSIZE(names))
    {
        timer->Stop();
        Log(L"lists exit");
        Application::Current->Exit();
        return;
    }
    Log(L"lists == " + ref new String(names[step]));
    try
    {
        switch (step)
        {
        case 0: view->SelectedIndex = 3; Watch(items->GetAt(4)); break;
        case 1: items->InsertAt(0, L"new"); break;
        case 2: items->RemoveAt(0); break;
        case 3: items->InsertAt(5, L"later"); break;
        case 4: items->SetAt(0, L"other"); break;
        case 5: items->SetAt(view->SelectedIndex, L"chosen"); break;
        case 6: view->SelectedIndex = 2; break;
        case 7: items->RemoveAt(2); break;
        case 8: watched = nullptr; items->Clear(); break;
        case 9: for (int i = 0; i < 200; i++) items->Append(L"row " + i.ToString()); break;
        case 10: view->SelectedIndex = 30; Scroller(view)->ChangeView(nullptr, 1000.0, nullptr, true); break;
        case 11: items->InsertAt(0, L"above"); break;
        case 12: items->RemoveAt(0); break;
        case 13: items->Append(L"below"); break;
        case 14:
        {
            groups = ref new List();
            groups->Append(Group(L"a"));
            groups->Append(Group(L"b"));
            auto source = ref new Data::CollectionViewSource();
            source->IsSourceGrouped = true;
            source->Source = groups;
            view->ItemsSource = source->View;
            break;
        }
        case 15: view->SelectedIndex = 4; break;
        case 16: safe_cast<List^>(groups->GetAt(0))->InsertAt(0, L"a0"); break;
        case 17: safe_cast<List^>(groups->GetAt(0))->RemoveAt(0); break;
        case 18:
            items = ref new List();
            for (int i = 0; i < 6; i++) items->Append(L"item " + i.ToString());
            view->SelectedIndex = -1;
            view->ItemsSource = items;
            view->SelectionMode = ListViewSelectionMode::Multiple;
            for (int i = 2; i < 5; i++) view->SelectedItems->Append(items->GetAt(i));
            break;
        case 19: items->InsertAt(0, L"new"); break;
        case 20: items->RemoveAt(0); break;
        case 21: items->SetAt(2, L"other"); break;
        case 22:
            items = ref new List();
            for (int i = 0; i < 60; i++) items->Append(i == 1 || i == 40 ? L"same" : L"row " + i.ToString());
            view->SelectionMode = ListViewSelectionMode::Single;
            view->ItemsSource = items;
            view->SelectedIndex = 40;
            break;
        case 23:
        {
            unsigned at = 0;
            bool found = items->IndexOf(view->SelectedItem, &at);
            Log(L"lists the application finds the selected item: " + (found ? at.ToString() : L"no"));
            break;
        }
        case 24: Scroller(view)->ChangeView(nullptr, 1500.0, nullptr, true); break;
        case 25: Scroller(view)->ChangeView(nullptr, 0.0, nullptr, true); break;
        case 26: Scroller(view)->ChangeView(nullptr, 1500.0, nullptr, true); break;
        case 27: case 28: case 30:
            items = ref new List();
            for (int i = 0; i < (step == 28 ? 30 : 100); i++) items->Append((step == 28 ? L"short " : L"long ") + i.ToString());
            view->ItemsSource = items;
            break;
        case 29: view->ItemsSource = nullptr; break;
        case 31: view->SelectedIndex = 40; Watch(items->GetAt(40)); break;
        case 32: Scroller(view)->ChangeView(nullptr, 1500.0, nullptr, true); Watch(items->GetAt(40)); break;
        case 33: Watch(items->GetAt(40)); view->ItemsSource = items; break;
        case 34:
            watched = nullptr;
            items = ref new List();
            for (int i = 0; i < 7; i++) items->Append(L"item " + i.ToString());
            view->SelectedIndex = -1;
            view->ItemsSource = items;
            view->SelectionMode = ListViewSelectionMode::Multiple;
            Choose({ items->GetAt(5), items->GetAt(1), items->GetAt(3) });
            break;
        case 35: items->RemoveAt(1); Log(L"lists left: " + Text(items->GetAt(2)) + L", " + Text(items->GetAt(4))); break;
        case 36: items->SetAt(4, L"other"); Choose({ items->GetAt(2), items->GetAt(0), items->GetAt(5) }); items->SetAt(5, L"another"); break;
        case 37: items->InsertAt(1, L"between"); break;
        case 38: Replace(items, { items->GetAt(0), items->GetAt(1), items->GetAt(2), items->GetAt(3), items->GetAt(4) }); break;
        case 39: Choose({ items->GetAt(3), items->GetAt(0) }); Replace(items, { items->GetAt(0), items->GetAt(3), items->GetAt(1), items->GetAt(2) }); break;
        case 40: Choose({ items->GetAt(3), items->GetAt(0) }); items->Append(L"last"); break;
        case 41: items->Clear(); break;
        case 42:
            for (int i = 0; i < 6; i++) items->Append(L"item " + i.ToString());
            Choose({ items->GetAt(3), items->GetAt(2) });
            break;
        case 43: items->InsertAt(0, L"new"); break;
        case 44: items->RemoveAt(4); break;
        case 45: Choose({ items->GetAt(2), items->GetAt(3) }); items->RemoveAt(0); break;
        case 46:
        {
            groups = ref new List();
            groups->Append(Group(L"a"));
            groups->Append(Group(L"b"));
            auto source = ref new Data::CollectionViewSource();
            source->IsSourceGrouped = true;
            source->Source = groups;
            view->ItemsSource = source->View;
            auto a = safe_cast<List^>(groups->GetAt(0)), b = safe_cast<List^>(groups->GetAt(1));
            Choose({ b->GetAt(0), a->GetAt(1), b->GetAt(2) });
            break;
        }
        case 47: safe_cast<List^>(groups->GetAt(0))->InsertAt(0, L"a0"); break;
        case 48: safe_cast<List^>(groups->GetAt(0))->RemoveAt(2); break;
        case 49: groups->InsertAt(0, Group(L"c")); break;
        case 50: { auto b = safe_cast<List^>(groups->GetAt(2)); Replace(b, { b->GetAt(0), b->GetAt(1), b->GetAt(2) }); break; }
        case 51: groups->RemoveAt(2); break;
        }
    }
    catch (Exception^ e) { Log(L"lists failed " + e->HResult.ToString()); }
    State(L"now");
    second = true;
}

bool XamlProbe::RunListSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\lists.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;

    items = ref new List();
    for (int i = 0; i < 6; i++) items->Append(L"item " + i.ToString());
    view = ref new ListView();
    view->Width = 300;
    view->Height = 300;
    view->HorizontalAlignment = HorizontalAlignment::Left;
    view->VerticalAlignment = VerticalAlignment::Top;
    view->ItemsSource = items;
    view->SelectionChanged += ref new SelectionChangedEventHandler([](Object^, SelectionChangedEventArgs^ e)
    {
        Log(L"lists selection changed, added " + First(e->AddedItems) + L", removed " + First(e->RemovedItems));
    });
    auto root = ref new Grid();
    root->Children->Append(view);
    Window::Current->Content = root;
    Window::Current->Activate();

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 2000000;        /* short, so that Windows does not suspend a probe in the background first */
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>(&Step);
    timer->Start();
    return true;
}
