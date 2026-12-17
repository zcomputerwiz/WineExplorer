// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\groups.txt: a grouped ListView while its groups and their items change. First with a CollectionViewSource
// declared in XAML (ItemsPath, a header template), then with one made in code, whose groups are the lists themselves.
#include "pch.h"
#include "GroupsPage.xaml.h"
#include <algorithm>
#include <functional>
#include <vector>

using namespace XamlProbe;
using namespace Platform;
using namespace Platform::Collections;
using namespace Windows::Foundation;
using namespace Windows::Foundation::Collections;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

static String^ Text(Object^ value) { return value ? value->ToString() : L"null"; }

/* the visible texts inside the list, with their height on it; a header's in brackets */
static void Texts(DependencyObject^ o, ListView^ list, std::vector<std::pair<double, String^>>& found)
{
    auto element = dynamic_cast<UIElement^>(o);
    if (element && (element->Visibility != Visibility::Visible || element->Opacity == 0)) return;
    auto text = dynamic_cast<TextBlock^>(o);
    if (text && text->ActualHeight > 0 && text->Text->Length())
    {
        auto y = text->TransformToVisual(list)->TransformPoint(Point(0, 0)).Y;
        if (y > -0.5 && y < list->ActualHeight) found.push_back({ y, text->Tag ? L"[" + text->Text + L"]" : text->Text });
    }
    for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(o); i++) Texts(Media::VisualTreeHelper::GetChild(o, i), list, found);
}

static void Replace(Object^ items, std::initializer_list<Object^> by);

static const int FIRST_STEPS = 20;      /* the steps in Step; those after them in MoreSteps */

GroupsPage::GroupsPage() : step(0), second(false), code(false), choose(false), again(0)
{
    InitializeComponent();
    source = Declared;
    List->SelectionChanged += ref new SelectionChangedEventHandler([this](Object^, SelectionChangedEventArgs^ e)
    {
        Log(L"groups selection changed, added " + (e->AddedItems->Size ? Text(e->AddedItems->GetAt(0)) : L"nothing") +
            L", removed " + (e->RemovedItems->Size ? Text(e->RemovedItems->GetAt(0)) : L"nothing"));
        if (choose && List->SelectedIndex == -1) { choose = false; List->SelectedIndex = 0; }
        if (again) { again--; Replace(groups, { groups->GetAt(0), groups->GetAt(1) }); }
    });
    Loaded += ref new RoutedEventHandler([this](Object^, RoutedEventArgs^)
    {
        timer = ref new DispatcherTimer();
        TimeSpan span;
        span.Duration = 2500000;
        timer->Interval = span;
        timer->Tick += ref new EventHandler<Object^>(this, &GroupsPage::Step);
        timer->Start();
    });
}

Object^ GroupsPage::Group(String^ name, int count)
{
    auto items = ref new Vector<Object^>();
    for (int i = 1; i <= count; i++) items->Append(name + i.ToString());
    if (code) return items;
    auto g = ref new ProbeGroup();
    g->Title = name;
    g->Items = items;
    return g;
}

IObservableVector<Object^>^ GroupsPage::ItemsOf(unsigned group)
{
    auto g = groups->GetAt(group);
    return code ? safe_cast<IObservableVector<Object^>^>(g) : safe_cast<ProbeGroup^>(g)->Items;
}

void GroupsPage::State(String^ what)
{
    String^ s = L"groups " + what + L": ";
    auto view = source->View;
    if (!view) s += L"no view";
    else
    {
        s += L"view " + view->Size.ToString() + L" items, current " + view->CurrentPosition.ToString() + L" " + Text(view->CurrentItem) + L", groups";
        auto g = view->CollectionGroups;
        if (!g) s += L" null";
        else for (unsigned i = 0; i < g->Size; i++)
            s += L" " + safe_cast<Data::ICollectionViewGroup^>(g->GetAt(i))->GroupItems->Size.ToString();
    }
    std::vector<std::pair<double, String^>> found;
    Texts(List, List, found);
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    s += L"; list " + List->Items->Size.ToString() + L" items, selected " + List->SelectedIndex.ToString() + L" " + Text(List->SelectedItem) + L", shows";
    for (auto& f : found) s += L" " + f.second;
    if (step >= FIRST_STEPS)
    {
        s += L"; " + List->SelectedItems->Size.ToString() + L" chosen, marked";
        for (unsigned i = 0; i < List->Items->Size; i++)
        {
            auto row = dynamic_cast<ListViewItem^>(List->ContainerFromIndex(i));
            if (row && row->IsSelected) s += L" " + Text(List->Items->GetAt(i));
        }
    }
    Log(s);
}

void GroupsPage::Anew(int a, int b, int c, int select)
{
    groups = ref new Vector<Object^>();
    if (a) groups->Append(Group(L"a", a));
    if (b) groups->Append(Group(L"b", b));
    if (c) groups->Append(Group(L"c", c));
    source->Source = groups;
    if (code) List->ItemsSource = source->View;
    if (select >= 0) List->SelectedIndex = select;
}

static void Try(String^ what, std::function<void()> f)
{
    try { f(); Log(L"groups " + what + L": done"); }
    catch (Exception^ e) { Log(L"groups " + what + L": " + e->HResult.ToString()); }
}

static void Where(String^ what, Data::ICollectionView^ view, bool moved)
{
    Log(L"groups " + what + (moved ? L": true" : L": false") + L", current " + view->CurrentPosition.ToString() +
        (view->IsCurrentBeforeFirst ? L", before the first" : L"") + (view->IsCurrentAfterLast ? L", after the last" : L""));
}

/* the items of a group replaced as a whole, which the list is told as one reset */
static void Replace(Object^ items, std::initializer_list<Object^> by)
{
    auto all = ref new Array<Object^>((unsigned)by.size());
    unsigned i = 0;
    for (auto item : by) all[i++] = item;
    safe_cast<Vector<Object^>^>(items)->ReplaceAll(all);
}

void GroupsPage::MoreSteps()
{
    auto view = source->View;
    auto last = groups ? groups->Size - 1 : 0;
    switch (step)
    {
    case 20: Anew(3, 3, 3, 4); break;
    case 21: groups->SetAt(0, Group(L"d", 2)); break;
    case 22: groups->InsertAt(1, Group(L"e", 0)); break;
    case 23: groups->InsertAt(2, Group(L"f", 2)); break;
    case 24: { auto items = ItemsOf(0); groups->RemoveAt(0); items->Clear(); break; }
    case 25: ItemsOf(2)->RemoveAt(1); break;
    case 26: List->SelectedIndex = List->Items->Size - 1; break;
    case 27: groups->RemoveAt(last); break;
    case 28: List->SelectedIndex = List->Items->Size - 1; break;
    case 29: ItemsOf(last)->Clear(); break;
    case 30: List->SelectedIndex = 0; break;
    case 31: groups->SetAt(1, Group(L"g", 3)); break;
    case 32: Anew(0, 0, 0, -1); break;
    case 33: groups->Append(Group(L"a", 2)); break;
    case 34: ItemsOf(0)->Append(L"more"); break;
    case 35: view->MoveCurrentToPosition(1); Where(L"move to an unknown item", view, view->MoveCurrentTo(L"unknown")); break;
    case 36:
        Where(L"move to the last", view, view->MoveCurrentToLast());
        Where(L"move to the next", view, view->MoveCurrentToNext());
        Where(L"move to the next again", view, view->MoveCurrentToNext());
        break;
    case 37:
        Where(L"move to the first", view, view->MoveCurrentToFirst());
        Where(L"move to the previous", view, view->MoveCurrentToPrevious());
        Where(L"move to the previous again", view, view->MoveCurrentToPrevious());
        Where(L"move to 100", view, view->MoveCurrentToPosition(100));
        break;
    case 38:
        Try(L"SetAt", [=] { view->SetAt(0, L"x"); });
        Try(L"InsertAt", [=] { view->InsertAt(0, L"x"); });
        Try(L"Append", [=] { view->Append(L"x"); });
        Try(L"RemoveAt", [=] { view->RemoveAt(0); });
        Try(L"RemoveAtEnd", [=] { view->RemoveAtEnd(); });
        Try(L"Clear", [=] { view->Clear(); });
        break;
    case 39: List->SelectionMode = ListViewSelectionMode::Multiple; Anew(3, 3, 0, -1); break;
    case 40: ItemsOf(0)->InsertAt(0, L"a0"); break;
    case 41: List->SelectionMode = ListViewSelectionMode::Extended; Anew(3, 3, 0, -1); break;
    case 42: List->SelectionMode = ListViewSelectionMode::None; Anew(3, 3, 0, -1); break;
    case 43: ItemsOf(0)->InsertAt(0, L"a0"); break;
    case 44: List->SelectionMode = ListViewSelectionMode::Single; List->IsSynchronizedWithCurrentItem = false; Anew(3, 3, 0, -1); break;
    case 45: List->SelectedIndex = 4; break;
    case 46: view->MoveCurrentToPosition(2); break;
    case 47:
    {
        auto alone = ref new Data::CollectionViewSource();
        auto a = ref new Vector<Object^>(), b = ref new Vector<Object^>(), both = ref new Vector<Object^>();
        for (int i = 1; i <= 3; i++) { a->Append(L"a" + i.ToString()); b->Append(L"b" + i.ToString()); }
        both->Append(a); both->Append(b);
        alone->IsSourceGrouped = true;
        alone->Source = both;
        auto v = alone->View;
        Where(L"alone", v, v->MoveCurrentToPosition(4));
        a->InsertAt(0, L"a0");
        Log(L"groups alone, inserted before: current " + v->CurrentPosition.ToString() + L" " + Text(v->CurrentItem));
        a->Clear();
        Log(L"groups alone, another group emptied: current " + v->CurrentPosition.ToString() + L" " + Text(v->CurrentItem));
        b->Clear();
        Log(L"groups alone, its group emptied: current " + v->CurrentPosition.ToString() + L" " + Text(v->CurrentItem));
        break;
    }
    case 48:
        if (!code)
        {
            auto context = ref new ProbeGroups();
            context->Groups = groups;
            DataContext = context;
        }
        Log(L"groups bound: " + (Bound->View ? Bound->View->Size.ToString() : L"no view") + L", its list " + Other->Items->Size.ToString());
        break;
    case 49:
        List->IsSynchronizedWithCurrentItem = nullptr;
        Anew(0, 3, 3, -1);
        groups->InsertAt(0, Group(L"e", 0));
        List->SelectedIndex = 2;
        break;
    case 50: ItemsOf(1)->RemoveAt(1); break;
    case 51: ItemsOf(2)->Clear(); break;
    case 52:
    {
        auto same = ref new Array<Object^>(3);
        same[0] = L"b1"; same[1] = L"b3"; same[2] = L"b4";
        safe_cast<Vector<Object^>^>(ItemsOf(1))->ReplaceAll(same);
        break;
    }
    case 53:
    {
        List->SelectedIndex = 1;
        auto same = ref new Array<Object^>(4);
        for (int i = 0; i < 3; i++) same[i] = groups->GetAt(i);
        same[3] = Group(L"d", 1);
        groups->ReplaceAll(same);
        break;
    }
    case 54: Anew(3, 3, 0, 4); break;
    case 55: choose = true; groups->RemoveAt(1); break;
    case 56:
    {
        choose = false;
        Anew(3, 3, 0, 4);
        auto b = ItemsOf(1);
        Replace(b, { b->GetAt(0), b->GetAt(1), b->GetAt(2), L"b4" });
        break;
    }
    case 57: List->SelectedIndex = 4; Replace(ItemsOf(1), { L"b1", L"b2", L"b3" }); break;
    case 58: List->SelectedIndex = 4; Replace(ItemsOf(1), { L"b1", L"x2", L"b3" }); break;
    case 59: List->SelectedIndex = 4; Replace(ItemsOf(0), { L"y1", L"y2", L"y3" }); break;
    case 60: Replace(ItemsOf(0), { L"a1", L"a2" }); break;
    case 61: Anew(3, 3, 0, 4); Replace(groups, { Group(L"a", 3), Group(L"b", 3) }); break;
    case 62: List->SelectedIndex = 4; Replace(groups, { groups->GetAt(1), groups->GetAt(0) }); break;
    case 63: List->SelectedIndex = 3; choose = true; Replace(groups, { Group(L"c", 2), Group(L"d", 3) }); break;
    case 64: choose = false; List->SelectedIndex = 3; choose = true; Replace(ItemsOf(1), { L"e1" }); break;
    case 65:
    {
        choose = false;
        Anew(3, 3, 0, 4);
        auto b = ItemsOf(1);
        Replace(b, { b->GetAt(0), L"b2", b->GetAt(1) });
        break;
    }
    case 66: groups->InsertAt(0, Group(L"c", 2)); break;
    case 67:
    {
        Anew(3, 3, 0, 4);
        auto b = ItemsOf(1);
        Replace(b, { b->GetAt(0), L"b2", b->GetAt(1) });
        Replace(b, { b->GetAt(0), L"x", b->GetAt(2) });
        break;
    }
    case 68:
    {
        Anew(3, 3, 0, 4);
        auto old = groups;
        groups = ref new Vector<Object^>();
        groups->Append(Group(L"a", 3));
        groups->Append(Group(L"b", 3));
        ItemsOf(0)->SetAt(0, L"b2");
        auto by = groups;
        groups = old;
        Replace(groups, { by->GetAt(0), by->GetAt(1) });
        break;
    }
    case 69: Anew(3, 3, 0, -1); again = 3; List->SelectedIndex = 4; break;
    case 70:
        Log(L"groups bound: " + (Bound->View ? Bound->View->Size.ToString() : L"no view") + L", its list " + Other->Items->Size.ToString());
        choose = false;
        again = 0;
        source->Source = nullptr;
        break;
    }
}

void GroupsPage::Step(Object^, Object^)
{
    static const wchar_t *const names[] = {
        L"two groups", L"select in the second group", L"insert in the first group", L"remove in the first group",
        L"append a group", L"append in the new group", L"insert a group at the start", L"insert in that group",
        L"remove the first group", L"replace a group", L"empty a group", L"replace all groups", L"insert a group after that",
        L"remove a group after that", L"append in the last group", L"current to the next", L"current to an item", L"clear", L"append after clear", L"no source",
        L"three groups, b2 selected", L"replace the group before with a smaller one", L"insert an empty group before b", L"insert a filled group before b",
        L"remove a group, then clear its list", L"remove the selected item", L"select the last", L"remove its group", L"select the last again",
        L"empty its group", L"select the first", L"replace its group", L"an empty source", L"append a filled group", L"append an item",
        L"current to an item that is not there", L"current past the last", L"current before the first", L"write to the view",
        L"multiple, a new source", L"insert before", L"extended, a new source", L"no selection, a new source", L"insert before, no selection",
        L"not synchronized, a new source", L"select, not synchronized", L"current to 2, not synchronized", L"a view without a list", L"a bound source",
        L"an empty group first, b3 selected", L"remove an item after the empty group", L"empty the group after", L"its group anew with one more",
        L"all groups anew with one more", L"two groups, b2 selected again", L"remove its group, the application selects the first",
        L"b2 selected, its group anew with the same items and one more", L"b2 selected, its group anew with equal items",
        L"b2 selected, its group anew with another in its place", L"x2 selected, the group before anew with as many", L"the group before anew with fewer",
        L"b2 selected, all groups anew with equal items", L"b2 selected, the same groups in another order",
        L"all groups anew, the application selects the first", L"its group anew, the application selects the first",
        L"b2 selected, its group anew with an equal item before it", L"insert a group before that",
        L"the same, then another item in the list's place", L"b2 selected, all groups anew with an equal item first too",
        L"select b2, the application replaces all groups by the same", L"the end" };
    if (second)
    {
        second = false;
        State(L"then");
        step++;
        return;
    }
    if (step == ARRAYSIZE(names) && !code)
    {
        code = true;
        step = 0;
        source = ref new Data::CollectionViewSource();
        Log(L"groups == a CollectionViewSource made in code");
        return;
    }
    if (step == ARRAYSIZE(names))
    {
        timer->Stop();
        Log(L"groups exit");
        Application::Current->Exit();
        return;
    }
    Log(L"groups == " + ref new String(names[step]));
    try
    {
        switch (step)
        {
        case 0:
            groups = ref new Vector<Object^>();
            groups->Append(Group(L"a", 3));
            groups->Append(Group(L"b", 3));
            source->IsSourceGrouped = true;
            source->Source = groups;
            if (code) List->ItemsSource = source->View;
            break;
        case 1: List->SelectedIndex = 4; break;
        case 2: ItemsOf(0)->InsertAt(0, L"a0"); break;
        case 3: ItemsOf(0)->RemoveAt(0); break;
        case 4: groups->Append(Group(L"c", 2)); break;
        case 5: ItemsOf(2)->Append(L"c3"); break;
        case 6: groups->InsertAt(0, Group(L"d", 1)); break;
        case 7: ItemsOf(0)->Append(L"d2"); break;
        case 8: groups->RemoveAt(0); break;
        case 9: groups->SetAt(2, Group(L"e", 2)); break;
        case 10: ItemsOf(0)->Clear(); break;
        case 11:
        {
            auto all = ref new Array<Object^>(2);
            all[0] = Group(L"f", 2);
            all[1] = Group(L"g", 2);
            groups->ReplaceAll(all);
            break;
        }
        case 12: groups->InsertAt(1, Group(L"h", 1)); break;
        case 13: groups->RemoveAt(2); break;
        case 14: ItemsOf(groups->Size - 1)->Append(L"last"); break;
        case 15: source->View->MoveCurrentToNext(); break;
        case 16: source->View->MoveCurrentTo(source->View->GetAt(source->View->Size - 1)); break;
        case 17: groups->Clear(); break;
        case 18: groups->Append(Group(L"i", 2)); break;
        case 19: source->Source = nullptr; break;
        default: MoreSteps(); break;
        }
    }
    catch (Exception^ e) { Log(L"groups failed " + e->HResult.ToString()); }
    State(L"now");
    second = true;
}

bool XamlProbe::RunGroupsSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\groups.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;
    Window::Current->Content = ref new GroupsPage();
    Window::Current->Activate();
    return true;
}
