// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\groups.txt: a grouped ListView while its groups and their items change. First with a CollectionViewSource
// declared in XAML (ItemsPath, a header template), then with one made in code, whose groups are the lists themselves.
#include "pch.h"
#include "GroupsPage.xaml.h"
#include <algorithm>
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

GroupsPage::GroupsPage() : step(0), second(false), code(false)
{
    InitializeComponent();
    source = Declared;
    List->SelectionChanged += ref new SelectionChangedEventHandler([](Object^, SelectionChangedEventArgs^ e)
    {
        Log(L"groups selection changed, added " + (e->AddedItems->Size ? Text(e->AddedItems->GetAt(0)) : L"nothing") +
            L", removed " + (e->RemovedItems->Size ? Text(e->RemovedItems->GetAt(0)) : L"nothing"));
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
    Log(s);
}

void GroupsPage::Step(Object^, Object^)
{
    static const wchar_t *const names[] = {
        L"two groups", L"select in the second group", L"insert in the first group", L"remove in the first group",
        L"append a group", L"append in the new group", L"insert a group at the start", L"insert in that group",
        L"remove the first group", L"replace a group", L"empty a group", L"replace all groups", L"insert a group after that",
        L"remove a group after that", L"append in the last group", L"current to the next", L"current to an item", L"clear", L"append after clear", L"no source" };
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
