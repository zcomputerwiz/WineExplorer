// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\bound.txt: lists whose ItemsSource is bound to the page's data context, one to a grouped view and one to
// a plain list: new sources, the same source announced again, and changes of the groups.
#include "pch.h"
#include "BoundPage.xaml.h"
#include <algorithm>
#include <vector>

using namespace XamlProbe;
using namespace Platform;
using namespace Platform::Collections;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

static String^ Text(Object^ value) { return value ? value->ToString() : L"null"; }

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(Media::VisualTreeHelper::GetChild(o, i));
    return found;
}

/* the visible texts inside the list, with their height on it */
static void Texts(DependencyObject^ o, ListView^ list, std::vector<std::pair<double, String^>>& found)
{
    auto element = dynamic_cast<UIElement^>(o);
    if (element && (element->Visibility != Windows::UI::Xaml::Visibility::Visible || element->Opacity == 0)) return;
    auto text = dynamic_cast<TextBlock^>(o);
    if (text && text->ActualHeight > 0 && text->Text->Length())
    {
        auto y = text->TransformToVisual(list)->TransformPoint(Point(0, 0)).Y;
        if (y > -0.5 && y < list->ActualHeight) found.push_back({ y, text->Text });
    }
    for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(o); i++) Texts(Media::VisualTreeHelper::GetChild(o, i), list, found);
}

static String^ Of(ListView^ list)
{
    String^ s = list->Items->Size.ToString() + L" items, selected " + list->SelectedIndex.ToString() + L" " + Text(list->SelectedItem) +
        L" of " + list->SelectedItems->Size.ToString() + L", marked";
    for (unsigned i = 0; i < list->Items->Size; i++)
    {
        auto row = dynamic_cast<ListViewItem^>(list->ContainerFromIndex(i));
        if (row && row->IsSelected) s += L" " + Text(list->Items->GetAt(i));
    }
    if (auto scroll = Scroller(list)) s += L", offset " + ((int)scroll->VerticalOffset).ToString();
    std::vector<std::pair<double, String^>> found;
    Texts(list, list, found);
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    s += L", shows";
    for (size_t i = 0; i < found.size() && i < 9; i++) s += L" " + found[i].second;
    return s;
}

BoundPage::BoundPage() : step(0), second(false), first(false), again(false)
{
    InitializeComponent();
    lists = ref new BoundLists();
    DataContext = lists;
    for (auto list : { Groups, Items })
        list->SelectionChanged += ref new SelectionChangedEventHandler([this](Object^ sender, SelectionChangedEventArgs^ e)
        {
            Log((safe_cast<FrameworkElement^>(sender)->Name == L"Groups" ? L"bound groups" : L"bound items") + L" selection changed, added " + (e->AddedItems->Size ? Text(e->AddedItems->GetAt(0)) : L"nothing") +
                L", removed " + (e->RemovedItems->Size ? Text(e->RemovedItems->GetAt(0)) : L"nothing") +
                L", " + safe_cast<ListView^>(sender)->Items->Size.ToString() + L" items");
            if (again && safe_cast<FrameworkElement^>(sender)->Name == L"Groups" && !e->AddedItems->Size) { again = false; Groups->SelectedIndex = 4; }
            if (first && safe_cast<FrameworkElement^>(sender)->Name == L"Groups" && !e->AddedItems->Size) { first = false; Groups->SelectedIndex = 0; }
        });
    Loaded += ref new RoutedEventHandler([this](Object^, RoutedEventArgs^)
    {
        timer = ref new DispatcherTimer();
        TimeSpan span;
        span.Duration = 2500000;
        timer->Interval = span;
        timer->Tick += ref new EventHandler<Object^>(this, &BoundPage::Step);
        timer->Start();
    });
}

static Vector<Object^>^ Some(String^ name, int count)
{
    auto list = ref new Vector<Object^>();
    for (int i = 1; i <= count; i++) list->Append(name + i.ToString());
    return list;
}

Data::ICollectionView^ BoundPage::Anew(int a, int b, int c)
{
    groups = ref new Vector<Object^>();
    if (a) groups->Append(Some(L"a", a));
    if (b) groups->Append(Some(L"b", b));
    if (c) groups->Append(Some(L"c", c));
    auto source = ref new Data::CollectionViewSource();
    source->IsSourceGrouped = true;
    source->Source = groups;
    return source->View;
}

void BoundPage::State(String^ what)
{
    auto view = dynamic_cast<Data::ICollectionView^>(lists->View);
    Log(L"bound groups " + what + L": " + (view ? L"view at " + view->CurrentPosition.ToString() + L"; " : L"") + Of(Groups));
    auto now = Items->SelectedIndex >= 0 ? Items->ContainerFromIndex(Items->SelectedIndex) : nullptr;
    Log(L"bound items " + what + L": " + Of(Items) + (now ? now == row ? L", the same row" : L", another row" : L""));
}

void BoundPage::Do()
{
    auto group = [this](unsigned i) { return safe_cast<Vector<Object^>^>(groups->GetAt(i)); };
    switch (step)
    {
    case 0: items = Some(L"long ", 100); lists->Items = items; break;
    case 1: Items->SelectedIndex = 40; break;
    case 2: Scroller(Items)->ChangeView(nullptr, 1500.0, nullptr, true); break;
    case 3: lists->Items = items; break;
    case 4: items->InsertAt(0, L"first"); break;
    case 5: items = Some(L"next ", 100); lists->Items = items; break;
    case 6: lists->Items = nullptr; break;
    case 7: lists->View = Anew(3, 3, 3); break;
    case 8: Groups->SelectedIndex = 4; break;
    case 9: group(1)->RemoveAt(0); break;
    case 10: group(2)->InsertAt(1, L"new"); break;
    case 11: lists->View = lists->View; break;
    case 12: { auto v = Anew(3, 3, 0); v->MoveCurrentToPosition(4); lists->View = v; break; }
    case 13: lists->View = Anew(0, 0, 0); break;
    case 14: groups->Append(Some(L"late ", 2)); break;
    case 15: Groups->SelectionMode = ListViewSelectionMode::Multiple; lists->View = Anew(3, 3, 0); break;
    case 16: Groups->SelectionMode = ListViewSelectionMode::Single; Groups->IsSynchronizedWithCurrentItem = false; lists->View = Anew(3, 3, 0); break;
    case 17: Groups->SelectedIndex = 4; break;
    case 18: group(1)->RemoveAt(0); break;
    case 19: Groups->IsSynchronizedWithCurrentItem = nullptr; lists->View = Anew(3, 3, 0); group(1)->RemoveAt(0); break;
    case 20: items = Some(L"plain ", 5); lists->View = items; break;
    case 21: items->InsertAt(0, L"first"); break;
    case 22: lists->Items = Anew(3, 3, 3); lists->View = lists->Items; break;
    case 23: Items->SelectedIndex = 4; break;
    case 24: group(1)->RemoveAt(0); break;
    case 25: Items->ItemsSource = Some(L"own ", 3); break;
    case 26: lists->Items = Some(L"not shown ", 3); break;
    case 27: Items->SetBinding(ItemsControl::ItemsSourceProperty, [] { auto b = ref new Data::Binding(); b->Path = ref new PropertyPath(L"Items"); return b; }()); break;
    case 28: lists->Items = Some(L"shown ", 3); break;
    case 29: lists->View = Anew(3, 3, 0); Groups->SelectedIndex = 4; again = true; lists->View = Some(L"plain ", 7); break;
    case 30: again = false; lists->View = Anew(3, 3, 0); Groups->SelectedIndex = 4; break;
    case 31:
    case 32:
    {
        first = step == 32;
        auto source = ref new Data::CollectionViewSource();
        auto all = ref new Vector<Object^>();
        all->Append(Some(first ? L"f" : L"d", 3));
        all->Append(Some(first ? L"g" : L"e", 3));
        source->IsSourceGrouped = true;
        source->Source = all;
        source->View->MoveCurrentToPosition(4);
        lists->View = source->View;
        break;
    }
    case 33:
        first = false;
        Groups->SelectionMode = ListViewSelectionMode::Multiple;
        Groups->SelectedItems->Clear();
        for (int i : { 4, 1 }) Groups->SelectedItems->Append(Groups->Items->GetAt(i));
        lists->View = Some(L"plain ", 7);
        break;
    case 34: Groups->SelectionMode = ListViewSelectionMode::Single; lists->Items = Anew(3, 3, 3); lists->View = lists->Items; Groups->SelectedIndex = 4; break;
    case 35: groups->RemoveAt(0); break;       /* the application ends here on Windows 10 */
    }
}

void BoundPage::Step(Object^, Object^)
{
    static const wchar_t *const names[] = {
        L"a long list", L"select index 40", L"scroll to 1500", L"the same list again", L"insert before", L"a new long list", L"no list",
        L"three groups", L"select b2", L"remove b1", L"insert in the third group", L"the same view again", L"a new view at b2", L"an empty view", L"append a group",
        L"multiple, a new view", L"not synchronized, a new view", L"select b2, not synchronized", L"remove b1, not synchronized",
        L"a new view, remove b1", L"a plain list", L"insert in the plain list", L"one view in both lists", L"select b2 in the other", L"remove b1 for both",
        L"a list set in code", L"the property changes", L"a binding set in code", L"the property changes again",
        L"b2 selected, the application selects again, a plain list", L"b2 selected in a view", L"another view with its current item there",
        L"the same, the application selects the first",
        L"two selected, a plain list", L"one view in both lists again", L"remove the first group for both" };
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
        Log(L"bound exit");
        Application::Current->Exit();
        return;
    }
    Log(L"bound == " + ref new String(names[step]));
    row = Items->SelectedIndex >= 0 ? Items->ContainerFromIndex(Items->SelectedIndex) : nullptr;
    try { Do(); }
    catch (Exception^ e) { Log(L"bound failed " + e->HResult.ToString()); }
    State(L"now");
    second = true;
}

bool XamlProbe::RunBoundSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\bound.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;
    Window::Current->Content = ref new BoundPage();
    Window::Current->Activate();
    return true;
}
