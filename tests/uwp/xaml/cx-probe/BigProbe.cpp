// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\bigtiles5000.txt or bigtiles1000.txt: a GridView of that many text tiles; with biglist5000.txt or
// biglist1000.txt the same strings in a ListView, which virtualizes, to compare on one machine. Logs the time to
// the first frame and to the first layout, then of a scroll to the end, with the number of item containers and the
// visible items the panel reports; the memory is read from outside in the pauses between the steps (6 seconds each).
#include "pch.h"
#include <vector>

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

static ListViewBase^ view;
static DispatcherTimer^ timer;
static LARGE_INTEGER started;
static int step, count;
static bool laidOut;
static EventRegistrationToken frame;
static String^ name;

static String^ Since()
{
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    return ((int)((now.QuadPart - started.QuadPart) * 1000 / f.QuadPart)).ToString() + L" ms";
}

static ScrollViewer^ Scroller(DependencyObject^ o)
{
    auto found = dynamic_cast<ScrollViewer^>(o);
    for (int i = 0; !found && i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
        found = Scroller(Media::VisualTreeHelper::GetChild(o, i));
    return found;
}

static String^ Made()
{
    auto panel = view->ItemsPanelRoot;
    auto last = view->ContainerFromIndex(count - 1);
    String^ seen = L"";
    try
    {
        if (auto grid = dynamic_cast<ItemsWrapGrid^>(panel)) seen = L", visible " + grid->FirstVisibleIndex.ToString() + L" to " + grid->LastVisibleIndex.ToString();
        if (auto stack = dynamic_cast<ItemsStackPanel^>(panel)) seen = L", visible " + stack->FirstVisibleIndex.ToString() + L" to " + stack->LastVisibleIndex.ToString();
    }
    catch (Exception^ e)
    {
        seen = L", visible items: error " + e->HResult.ToString();
    }
    return (panel ? panel->Children->Size.ToString() : L"no panel") + L" containers, the last item " + (last ? L"has one" : L"has none") + seen;
}

/* where an element inside a row is: " in row N", " in a row's container without an item", " outside the rows" */
static String^ InRow(DependencyObject^ o)
{
    for (auto p = o ? Media::VisualTreeHelper::GetParent(o) : nullptr; p; p = Media::VisualTreeHelper::GetParent(p))
        if (auto item = dynamic_cast<Primitives::SelectorItem^>(p))
        {
            auto index = view->IndexFromContainer(item);
            return index >= 0 ? L" in row " + index.ToString() : L" in a row's container without an item";
        }
    return L" outside the rows";
}

/* the focused element: a row by its index, else its type (and the row it is in), with its focus state */
static String^ Focus()
{
    auto focused = Input::FocusManager::GetFocusedElement();
    if (!focused) return L"nothing";
    String^ what = focused->GetType()->FullName;
    if (auto item = dynamic_cast<Primitives::SelectorItem^>(focused))
    {
        auto index = view->IndexFromContainer(item);
        what = index >= 0 ? L"row " + index.ToString() : L"a row's container without an item";
    }
    else if (auto element = dynamic_cast<DependencyObject^>(focused))
        what += InRow(element);
    if (auto control = dynamic_cast<Control^>(focused))
    {
        auto state = control->FocusState;
        what += state == FocusState::Keyboard ? L" by keyboard" : state == FocusState::Pointer ? L" by pointer" :
            state == FocusState::Programmatic ? L" programmatic" : L" unfocused";
    }
    return what;
}

static String^ Offset()
{
    auto scroll = Scroller(view);
    return scroll ? L"offset " + ((int)scroll->VerticalOffset).ToString() + L" of " + ((int)scroll->ScrollableHeight).ToString() : L"no scroller";
}

/* the item text at a row container's index, empty when o is not a row with an item */
static Platform::Collections::Vector<Object^>^ items;
static String^ RowItem(Object^ o)
{
    if (auto item = dynamic_cast<Primitives::SelectorItem^>(o))
    {
        auto index = view->IndexFromContainer(item);
        if (index >= 0 && index < (int)items->Size)
            if (auto text = dynamic_cast<String^>(items->GetAt(index)))
                return L"'" + text + L"'";
    }
    return L"";
}

static bool keys, keysinsert, wheel, del, dellast, delinner, delscrolled, held, into, move, nobiv, nobivkeys;

/* the first element of type T below o, depth first */
template <typename T> static T^ Descendant(DependencyObject^ o)
{
    if (!o) return nullptr;
    for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(o); i++)
    {
        auto child = Media::VisualTreeHelper::GetChild(o, i);
        if (auto found = dynamic_cast<T^>(child)) return found;
        if (auto found = Descendant<T>(child)) return found;
    }
    return nullptr;
}

/* the keys sessions (BXAML-33 offset before Tab): from "keys ready" on, every offset the scroller reaches, with the
   time, so the log shows whether the scroll after Down comes before Tab or only with it */
static bool watching;
static void WatchKeys()
{
    if (watching) return;
    watching = true;
    if (auto scroll = Scroller(view))
        scroll->ViewChanged += ref new EventHandler<ScrollViewerViewChangedEventArgs^>([](Object^ sender, ScrollViewerViewChangedEventArgs^ e)
        {
            auto scroll = safe_cast<ScrollViewer^>(sender);
            Log(name + L" view changed at " + Since() + L": offset " + ((int)scroll->VerticalOffset).ToString() +
                (e->IsIntermediate ? L", intermediate" : L", final"));
        });
}

/* COM identity: the IUnknown of an object (BXAML-35); the objects compared stay alive, so the pointer is kept */
static IUnknown* Identity(Object^ o)
{
    IUnknown* unknown = nullptr;
    if (o) reinterpret_cast<IUnknown*>(o)->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&unknown));
    if (unknown) unknown->Release();
    return unknown;
}

static String^ SameIdentity(Object^ a, Object^ b)
{
    String^ unknown = Identity(a) && Identity(a) == Identity(b) ? L"IUnknown same" : L"IUnknown different";
    return unknown + (Object::ReferenceEquals(a, b) ? L", reference equal" : L", reference not equal");
}
static Object^ heldBefore; /* biglistheld1000: the focused container before the change */

/* the container focused before the change carries this Tag: on XamlShim, Object::ReferenceEquals found the focused
   container another one although the focus did not move (no focus events); why is not checked yet */
static bool SameAsBefore(FrameworkElement^ element)
{
    auto tag = dynamic_cast<String^>(element->Tag);
    return tag && String::CompareOrdinal(tag, L"focused before the change") == 0;
}

/* each container against the item at its index: how many hold another item, how many items have two containers */
static String^ Bound()
{
    int wrong = 0, twice = 0, bound = 0;
    std::vector<String^> seen;
    auto children = view->ItemsPanelRoot->Children;
    for (unsigned i = 0; i < children->Size; i++)
    {
        UIElement^ child = children->GetAt(i);
        auto item = dynamic_cast<ContentControl^>(child);
        if (!item) continue;
        auto index = view->IndexFromContainer(item);
        if (index < 0) continue;
        bound++;
        auto content = dynamic_cast<String^>(item->Content);
        if (index >= (int)items->Size || !content || String::CompareOrdinal(content, safe_cast<String^>(items->GetAt(index))) != 0) wrong++;
        for (auto s : seen) if (content && String::CompareOrdinal(s, content) == 0) twice++;
        if (content) seen.push_back(content);
    }
    /* the focused container's own item: the focus must stay on the item it was on (row 50), whatever its index */
    String^ focusedItem = L"no focused item";
    /* expected after the change (BXAML-28 review): the focus on 'row 50', now index 49, in the same container as
       before, every container on its own item, no item in two */
    bool expected = false;
    if (auto focused = dynamic_cast<ContentControl^>(Input::FocusManager::GetFocusedElement()))
        if (auto text = dynamic_cast<String^>(focused->Content))
        {
            auto index = view->IndexFromContainer(focused);
            focusedItem = L"focus on '" + text + L"' at index " + index.ToString() +
                (heldBefore ? (SameAsBefore(focused) ? L", the same container as before" : L", another container than before") : L"") +
                /* for comparison with Windows: whether a reference comparison also finds it the same */
                (heldBefore ? (Object::ReferenceEquals(heldBefore, focused) ? L" (reference equal)" : L" (reference not equal)") : L"");
            expected = SameAsBefore(focused) && String::CompareOrdinal(text, L"row 50") == 0 && index == 49;
        }
    expected = expected && wrong == 0 && twice == 0;
    return bound.ToString() + L" bound containers, " + wrong.ToString() + L" with another item than their index's, " + twice.ToString() + L" items in two, " + focusedItem +
        (heldBefore ? (expected ? L" (as expected)" : L" (NOT as expected)") : L"");
}

static void Step(Object^, Object^)
{
    /* the scroll only once the first layout is done: the next tick */
    if (!laidOut) return;
    if (held)
    {
        /* biglistheld1000 (BXAML-29 review R1): row 50 focused by keyboard, the list scrolled far from it (its
           container held), then in one turn the application removes item 0 and scrolls the item now at index 50
           (row 51 before) into view: no container may be handed back for an index whose item it does not hold */
        if (step == 0)
        {
            if (auto scroll = Scroller(view)) scroll->ChangeView(nullptr, 2000.0, nullptr, true);
            view->UpdateLayout();
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(50));
            Log(name + L" focus row 50 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
            /* BXAML-35: the same element by three routes */
            auto focusedNow = Input::FocusManager::GetFocusedElement();
            Log(name + L" identity, ContainerFromIndex(50) and GetFocusedElement: " + SameIdentity(view->ContainerFromIndex(50), focusedNow) +
                L"; ContainerFromItem(row 50) and GetFocusedElement: " + SameIdentity(view->ContainerFromItem(items->GetAt(50)), focusedNow) +
                L"; ContainerFromIndex(50) twice: " + SameIdentity(view->ContainerFromIndex(50), view->ContainerFromIndex(50)));
            if (auto scroll = Scroller(view)) scroll->ChangeView(nullptr, 20000.0, nullptr, true);
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" before the change: " + Focus() + L", " + Offset() + L", " + Made());
            }));
        }
        else if (step == 1)
        {
            auto target = items->GetAt(51);
            heldBefore = Input::FocusManager::GetFocusedElement();
            if (auto before = dynamic_cast<FrameworkElement^>(heldBefore)) before->Tag = L"focused before the change";
            /* every offset the scroller reaches from the change on, with its time (BXAML-41) */
            WatchKeys();
            Log(name + L" == remove item 0, scroll " + safe_cast<String^>(target) + L" (now index 50) into view, one turn, at " + Since() + L", " + Offset());
            items->RemoveAt(0);
            view->ScrollIntoView(target);
            Log(name + L" at once: " + Bound() + L", " + Focus());
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" after the layout: " + Bound() + L", " + Focus() + L", " + Offset() + L", " + Made());
            }));
        }
        else
        {
            timer->Stop();
            Log(name + L" a tick later: " + Bound() + L", " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (into)
    {
        /* bigtilesinto5000 (BXAML-29 review R2): ScrollIntoView of tile 4000, then back to the top: the offset near
           its line's (floor(4000 / per line) * line height), no jump on the way back */
        auto scroll = Scroller(view);
        if (step == 0)
        {
            Log(name + L" == ScrollIntoView tile 4000, extent " + (scroll ? ((int)scroll->ExtentHeight).ToString() : L"?"));
            view->ScrollIntoView(items->GetAt(4000));
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([scroll]
            {
                view->UpdateLayout();
                auto tile = dynamic_cast<FrameworkElement^>(view->ContainerFromIndex(4000));
                Log(name + L" after ScrollIntoView: " + Offset() + L" (extent " + (scroll ? ((int)scroll->ExtentHeight).ToString() : L"?") + L"), tile 4000 " +
                    (tile ? L"has a container" : L"has none") + L", " + Made());
            }));
        }
        else if (step == 1)
        {
            Log(name + L" == back to the top");
            if (scroll) scroll->ChangeView(nullptr, 0.0, nullptr, true);
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([scroll]
            {
                view->UpdateLayout();
                Log(name + L" at the top: " + Offset() + L" (extent " + (scroll ? ((int)scroll->ExtentHeight).ToString() : L"?") + L"), " + Made());
            }));
        }
        else
        {
            timer->Stop();
            Log(name + L" a tick later: " + Offset() + L" (extent " + (scroll ? ((int)scroll->ExtentHeight).ToString() : L"?") + L"), " + Made());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (del)
    {
        /* biglistdel1000: row 2 focused by keyboard and scrolled partly out of view (rows of 40 px: row 2 at 80 to 120,
           the offset 100), then the application deletes item 2: Windows moves the focus to the next row and brings it
           into view */
        /* biglistdellast1000 (BXAML-34 review S2): the list at 0 (500 px: rows 0 to 11 whole, row 12 at 480 to 520
           partly below the edge), row 11 focused and deleted: the row after it moves up into a whole slot */
        /* biglistdelscrolled1000 (BXAML-39): the list at 100 (rows 3 to 14 whole, row 14 at 560 to 600 the last whole
           row), row 14 focused and deleted. Bringing the new focused row into view with the 20 px padding gives 120 at
           its slot after the delete's layout (560 to 600), 160 at its slot before it (row 15, 600 to 640) */
        int at = dellast ? 11 : delscrolled ? 14 : 2;
        double start = dellast ? 0.0 : 100.0;
        if (step == 0)
        {
            /* row 2 selected too (BXAML-28 review A3): the focus events log SelectedIndex, to see whether it is
               updated before or after the focus moves */
            view->SelectedIndex = at;
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(at));
            if (delinner)
            {
                /* biglistdelinner1000 (BXAML-36 review N3): the focus on the CheckBox in row 2's template, not on the
                   row; its own LostFocus is logged too, whether or not it still reaches the list */
                auto box = Descendant<CheckBox>(row);
                if (box)
                {
                    box->LostFocus += ref new RoutedEventHandler([](Object^ sender, RoutedEventArgs^)
                    {
                        Log(name + L" event LostFocus on the focused CheckBox itself," + InRow(safe_cast<DependencyObject^>(sender)) + L", " + Offset());
                    });
                    box->Unloaded += ref new RoutedEventHandler([](Object^, RoutedEventArgs^)
                    {
                        Log(name + L" event Unloaded of the focused CheckBox, " + Focus());
                    });
                }
                Log(name + L" select row " + at.ToString() + L", focus its CheckBox by keyboard: " + (box && box->Focus(FocusState::Keyboard) ? L"taken" : L"refused") +
                    L", SelectedIndex " + view->SelectedIndex.ToString() + L", " + Focus());
            }
            else
                Log(name + L" select and focus row " + at.ToString() + L" by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused") +
                    L", SelectedIndex " + view->SelectedIndex.ToString());
            if (auto scroll = Scroller(view)) scroll->ChangeView(nullptr, start, nullptr, true);
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" before the delete: " + Focus() + L", " + Offset());
            }));
        }
        else if (step == 1)
        {
            /* every offset the scroller reaches from the delete on, with its time (BXAML-39) */
            WatchKeys();
            Log(name + L" == delete item " + at.ToString() + L" (" + safe_cast<String^>(items->GetAt(at)) + L") at " + Since() + L", " + Offset());
            items->RemoveAt(at);
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" after the delete: " + Focus() + L", " + Offset() + L", " + Made());
            }));
        }
        else
        {
            timer->Stop();
            Log(name + L" a tick later: " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (keysinsert)
    {
        /* biglistkeysinsert: row 11 focused by keyboard, then a new item inserted at index 0 before Down and Tab */
        if (step == 0)
        {
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(11));
            Log(name + L" focus row 11 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
        }
        else if (step == 1)
        {
            view->UpdateLayout();
            Log(name + L" == insert at 0, focused " + Focus());
            items->InsertAt(0, ref new String(L"inserted 0"));
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                String^ item = RowItem(Input::FocusManager::GetFocusedElement());
                Log(name + L" after insert: focused " + Focus() + L", item " + (item->Length() ? item : L"none") + L", " + Offset() + L", " + Made());
                WatchKeys();
                Log(name + L" keys ready");
            }));
        }
        else if (step >= 9)
        {
            timer->Stop();
            Log(name + L" a tick later: " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (nobivkeys)
    {
        /* biglistnobivkeys1000 (BXAML-37 review M1): the scroller's BringIntoViewOnFocusChange false, the list at 0 (rows
           of 40 px, 500 px: row 11 at 440 to 480 the last whole row), row 11 focused by keyboard; the runner presses Down
           (and then Tab): WinUI's arrow keys scroll the new row to the viewport edge whatever the property (20 px) */
        if (step == 0)
        {
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(11));
            Log(name + L" focus row 11 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
        }
        else if (step == 1)
        {
            view->UpdateLayout();
            Log(name + L" before the keys: " + Focus() + L", " + Offset());
            WatchKeys();
            Log(name + L" keys ready");
        }
        else if (step >= 9)
        {
            timer->Stop();
            Log(name + L" a tick later: " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (nobiv)
    {
        /* biglistnobiv1000 (BXAML-37), the list at 100 (rows of 40 px): row 2 (80 to 120, partly out of view) focused by
           keyboard, then row 18 (720 to 760, out of view, with a container) asked to come into view with StartBringIntoView, then item 40 with ScrollIntoView. With
           BringIntoViewOnFocusChange false, WinUI's ScrollViewer declines the first two (they are not forced into
           view); ScrollIntoView scrolls the list directly */
        auto after = [](String^ what)
        {
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([what]
            {
                view->UpdateLayout();
                Log(name + L" after " + what + L": " + Focus() + L", " + Offset());
            }));
        };
        if (step == 0)
        {
            if (auto scroll = Scroller(view))
                Log(name + L" BringIntoViewOnFocusChange " + (scroll->BringIntoViewOnFocusChange ? L"true" : L"false"));
            if (auto scroll = Scroller(view)) scroll->ChangeView(nullptr, 100.0, nullptr, true);
            after(L"the scroll to 100");
        }
        else if (step == 1)
        {
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(2));
            Log(name + L" focus row 2 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused"));
            after(L"the focus");
        }
        else if (step == 2)
        {
            auto row = dynamic_cast<UIElement^>(view->ContainerFromIndex(18));
            Log(name + L" StartBringIntoView row 18: " + (row ? L"asked" : L"no container"));
            if (row) row->StartBringIntoView();
        }
        else if (step == 3)
        {
            Log(name + L" a tick after StartBringIntoView: " + Focus() + L", " + Offset());
            view->ScrollIntoView(items->GetAt(40));
            after(L"ScrollIntoView item 40");
        }
        else
        {
            timer->Stop();
            Log(name + L" a tick later: " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (move)
    {
        /* biglistmove1000 (BXAML-28 review A2): row 5 focused by keyboard; an IObservableVector has no move
           notification, so an application moves an item by RemoveAt and InsertAt: first an item before the focused
           one (row 2 to index 8: the focused row 5 is then index 4), then the focused item itself (index 4 to 1) */
        if (step == 0)
        {
            auto row = dynamic_cast<Control^>(view->ContainerFromIndex(5));
            Log(name + L" focus row 5 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused") + L", " + Focus());
        }
        else if (step == 1)
        {
            Log(name + L" == move row 2 to index 8 (RemoveAt 2, InsertAt 8)");
            auto item = items->GetAt(2);
            items->RemoveAt(2);
            items->InsertAt(8, item);
            Log(name + L" at once: " + Focus());
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" after the layout: " + Focus() + L", " + Offset());
            }));
        }
        else if (step == 2)
        {
            Log(name + L" == move the focused " + safe_cast<String^>(items->GetAt(4)) + L" to index 1 (RemoveAt 4, InsertAt 1)");
            auto item = items->GetAt(4);
            items->RemoveAt(4);
            items->InsertAt(1, item);
            Log(name + L" at once: " + Focus());
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
            {
                view->UpdateLayout();
                Log(name + L" after the layout: " + Focus() + L", " + Offset());
            }));
        }
        else
        {
            timer->Stop();
            Log(name + L" a tick later: " + Focus() + L", " + Offset());
            Log(name + L" exit");
            Application::Current->Exit();
        }
        step++;
        return;
    }
    if (step == 0 && wheel)
    {
        /* biglistwheel1000: row 2 focused by keyboard, then the runner turns the wheel over the list until it is far
           out of view; the list's focus events are logged as they come */
        step++;
        auto row = dynamic_cast<Control^>(view->ContainerFromIndex(2));
        Log(name + L" focus row 2 by keyboard: " + (row && row->Focus(FocusState::Keyboard) ? L"taken" : L"refused") + L", " + Focus());
        Log(name + L" wheel ready");
        return;
    }
    if (step++ == 0)
    {
        Log(name + L" == scroll to the end");
        auto scroll = Scroller(view);
        QueryPerformanceCounter(&started);
        if (scroll)
        {
            auto asked = scroll->ScrollableHeight;
            auto taken = scroll->ChangeView(nullptr, asked, nullptr, true);
            Log(name + L" asked for " + ((int)asked).ToString() + L" (extent " + ((int)scroll->ExtentHeight).ToString() + L", viewport " +
                ((int)scroll->ViewportHeight).ToString() + L"): " + (taken ? L"taken" : L"refused") + L", offset at once " + ((int)scroll->VerticalOffset).ToString());
        }
        view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([scroll]
        {
            view->UpdateLayout();
            Log(name + L" scrolled after " + Since() + L", offset " + (scroll ? ((int)scroll->VerticalOffset).ToString() + L" of " +
                ((int)scroll->ScrollableHeight).ToString() : L"no scroller") + L", " + Made());
        }));
        return;
    }
    if (step == 2)
    {
        /* where the scroll ended, a tick later, and where the focus is */
        if (auto scroll = Scroller(view))
            Log(name + L" a tick later: offset " + ((int)scroll->VerticalOffset).ToString() + L" of " + ((int)scroll->ScrollableHeight).ToString() +
                L" (extent " + ((int)scroll->ExtentHeight).ToString() + L"), " + Made());
        Log(name + (wheel ? L" focus after the wheel: " : L" focus after the scroll: ") + Focus());
        /* the runner presses Down, then Tab (real keys) once it reads this; the key handler logs each */
        if (keys) { WatchKeys(); Log(name + L" keys ready"); return; }
    }
    timer->Stop();
    Log(name + L" exit");
    Application::Current->Exit();
}

bool XamlProbe::RunBigSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    for (auto stem : { L"bigtiles5000", L"bigtiles1000", L"biglist5000", L"biglist1000", L"biglistkeys1000", L"biglistwheel1000", L"biglistdel1000",
                       L"biglistheld1000", L"bigtilesinto5000", L"biglistmove1000", L"biglistdellast1000", L"biglistnobiv1000", L"biglistnobivkeys1000",
        L"biglistdelinner1000", L"biglistdelscrolled1000", L"biglistkeysinsert" })
        if (GetFileAttributesW((folder + L"\\" + ref new String(stem) + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES) name = ref new String(stem);
    if (!name) return false;
    bool tiles = wcsncmp(name->Data(), L"bigtiles", 8) == 0;
    /* biglistkeys1000: biglist1000, then Down and Tab pressed by the runner after the scroll */
    keys = wcsncmp(name->Data(), L"biglistkeys", 11) == 0;
    keysinsert = wcsncmp(name->Data(), L"biglistkeysinsert", 17) == 0;
    wheel = wcsncmp(name->Data(), L"biglistwheel", 12) == 0;
    del = wcsncmp(name->Data(), L"biglistdel", 10) == 0;
    dellast = wcsncmp(name->Data(), L"biglistdellast", 14) == 0;
    delinner = wcsncmp(name->Data(), L"biglistdelinner", 15) == 0;
    delscrolled = wcsncmp(name->Data(), L"biglistdelscrolled", 18) == 0;
    held = wcsncmp(name->Data(), L"biglistheld", 11) == 0;
    into = wcsncmp(name->Data(), L"bigtilesinto", 12) == 0;
    move = wcsncmp(name->Data(), L"biglistmove", 11) == 0;
    nobiv = wcsncmp(name->Data(), L"biglistnobiv", 12) == 0;
    nobivkeys = wcsncmp(name->Data(), L"biglistnobivkeys", 16) == 0;
    /* the count: the name's trailing digits; biglistkeysinsert has none and uses 1000 */
    auto digits = name->Data();
    while (*digits && !iswdigit(*digits)) digits++;
    count = keysinsert ? 1000 : _wtoi(digits);
    /* each key as it goes down, before the XAML elements handle it: where the focus and the list are at that moment */
    Window::Current->CoreWindow->Dispatcher->AcceleratorKeyActivated += ref new TypedEventHandler<Windows::UI::Core::CoreDispatcher^, Windows::UI::Core::AcceleratorKeyEventArgs^>(
        [](Windows::UI::Core::CoreDispatcher^, Windows::UI::Core::AcceleratorKeyEventArgs^ e)
        {
            if (!(keys || nobivkeys) || step < 2 || e->EventType != Windows::UI::Core::CoreAcceleratorKeyEventType::KeyDown) return;
            String^ key = e->VirtualKey == Windows::System::VirtualKey::Down ? L"Down" : e->VirtualKey == Windows::System::VirtualKey::Tab ? L"Tab" :
                ((int)e->VirtualKey).ToString();
            Log(name + L" " + key + L" goes down at " + Since() + L": " + Focus() + L", " + Offset());
        });
    Window::Current->CoreWindow->KeyUp +=ref new TypedEventHandler<Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^>(
        [](Windows::UI::Core::CoreWindow^, Windows::UI::Core::KeyEventArgs^ e)
        {
            if (!(keys || nobivkeys) || step < 2) return;
            String^ key = e->VirtualKey == Windows::System::VirtualKey::Down ? L"Down" : e->VirtualKey == Windows::System::VirtualKey::Tab ? L"Tab" :
                ((int)e->VirtualKey).ToString();
            /* after the key's own handling and the layout it causes */
            view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([key]
            {
                view->UpdateLayout();
                String^ item = keysinsert ? RowItem(Input::FocusManager::GetFocusedElement()) : L"";
                Log(name + L" after " + key + L": " + Focus() + (keysinsert ? L", item " + (item->Length() ? item : L"none") : L"") + L", " + Offset() + L", " + Made());
            }));
        });

    Log(name + L" == first layout of " + (tiles ? L"a GridView" : L"a ListView") + L" of " + count.ToString());
    QueryPerformanceCounter(&started);
    items = ref new Platform::Collections::Vector<Object^>();
    for (int i = 0; i < count; i++) items->Append((tiles ? L"tile " : L"row ") + i.ToString());
    if (tiles) view = ref new GridView(); else view = ref new ListView();
    view->Width = 600;
    view->Height = 500;
    view->HorizontalAlignment = HorizontalAlignment::Left;
    view->VerticalAlignment = VerticalAlignment::Top;
    /* biglistdelinner1000: each row a CheckBox with the item's text (rows stay 40 px: the CheckBox is 32) */
    if (delinner)
        view->ItemTemplate = safe_cast<DataTemplate^>(Markup::XamlReader::Load(
            L"<DataTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'><CheckBox Content='{Binding}' /></DataTemplate>"));
    view->ItemsSource = items;
    /* biglistnobiv1000 (BXAML-37): the list's scroller does not bring elements into view on its own (the attached
       property on the list reaches its template's ScrollViewer) */
    if (nobiv) ScrollViewer::SetBringIntoViewOnFocusChange(view, false);
    /* biglistnobivkeys1000: no selection, so only the arrow keys' own scroll can bring the row into view */
    if (nobivkeys) view->SelectionMode = ListViewSelectionMode::None;
    if (wheel || del || held || move || keys || nobiv)
    {
        /* the focus events the list sees (they bubble from its rows), with the row they come from */
        auto source = [](Object^ o) -> String^
        {
            if (!o) return L"nothing";
            auto item = dynamic_cast<Primitives::SelectorItem^>(o);
            if (!item) return o->GetType()->FullName + InRow(dynamic_cast<DependencyObject^>(o));
            auto index = view->IndexFromContainer(item);
            if (index < 0) return L"a container without an item";
            return L"row " + index.ToString();
        };
        view->GotFocus += ref new RoutedEventHandler([source](Object^, RoutedEventArgs^ e)
        {
            String^ item = keysinsert ? RowItem(e->OriginalSource) : L"";
            Log(name + L" event GotFocus " + source(e->OriginalSource) + (item->Length() ? L", item " + item : L"") +
                L", " + Offset() + (del ? L", SelectedIndex " + view->SelectedIndex.ToString() : L""));
        });
        view->LostFocus += ref new RoutedEventHandler([source](Object^, RoutedEventArgs^ e)
        {
            Log(name + L" event LostFocus " + source(e->OriginalSource) + L", " + Offset() + (del ? L", SelectedIndex " + view->SelectedIndex.ToString() : L""));
        });
        if (del)
            view->SelectionChanged += ref new SelectionChangedEventHandler([](Object^, SelectionChangedEventArgs^ e)
            {
                Log(name + L" event SelectionChanged, " + e->RemovedItems->Size.ToString() + L" removed, " + e->AddedItems->Size.ToString() +
                    L" added, SelectedIndex " + view->SelectedIndex.ToString());
            });
    }
    auto root = ref new Grid();
    root->Children->Append(view);
    Window::Current->Content = root;
    Window::Current->Activate();
    /* XamlShim may not have CompositionTarget: the session goes on without the first frame */
    try
    {
        frame = Media::CompositionTarget::Rendering += ref new EventHandler<Object^>([](Object^, Object^)
        {
            Media::CompositionTarget::Rendering -= frame;
            Log(name + L" first frame after " + Since());
        });
    }
    catch (Exception^ e)
    {
        Log(name + L" no CompositionTarget.Rendering: " + e->HResult.ToString());
    }
    view->Dispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, ref new Windows::UI::Core::DispatchedHandler([]
    {
        view->UpdateLayout();
        Log(name + L" laid out after " + Since() + L", " + Made());
        laidOut = true;
    }));

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 60000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>(&Step);
    timer->Start();
    return true;
}
