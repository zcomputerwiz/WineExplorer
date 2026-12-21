// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\focusplain.txt, focusdialog.txt or focuspopup.txt: which element has the focus when a window opens (no
// input is made): a button and a text box alone, then with a ContentDialog shown or a Popup opened when the content has
// loaded. Logs the focused element after three seconds; ends after four. focusdialogtwo.txt: a second dialog shown
// while the first is open; focusdialogagain.txt: the dialog shown again from its first completed handler.
// focusplainrev.txt: the text box before the button; focusplaintwo.txt: two buttons, no text box (BXAML-50). Since
// 1.0.86.0 every focus session also traces each focus change and the window's activation ("trace N ms"), with Shift's
// state and the pointer's place against the window. Since 1.0.87.0 (BXAML-51) the trace also has LostFocus, each
// change's CorrelationId (as "change N", numbered in order of first sight, so that runs compare), and
// focusredirect.txt: two buttons and a text box; at 1 s the code focuses the text box and a LosingFocus handler
// redirects it to the second button (TrySetNewFocusedElement), at 2 s a GettingFocus handler cancels a focus to the
// text box (TryCancel). Since 1.0.89.0 (BXAML-52) focusactivated.txt: the plain layout, and the window's Activated
// handler focuses the text box by code at the first activation (Windows: the start focus follows Activated, so the text
// box gets it with no focus on the first button before). Since 1.0.90.0 (BXAML-52 follow-up) focusreactivate.txt: the
// plain layout; at 1 s a second view (CoreApplication.CreateNewView) is shown standalone, which deactivates the window,
// at 2 s the app switches back to the main view and closes the second (SwitchAsync with ConsolidateViews): the focus
// events of the deactivation and of the reactivation (WinUI calls SetWindowFocus at each activation change).
// Since 1.0.93.0 (BXAML-56) focusdialogpair.txt: the dialog's content is its text box and then a button
// ('dialogbutton'), so that the focus leaving the text box as the dialog closes has a next element inside the dialog's
// content; focusdialogrestore.txt: the page's text box focused by code before the dialog is shown, so that the focus has
// an element to go back to when the dialog closes. Since 1.0.94.0 (BXAML-56 review: popups other than the dialog)
// focusflyout.txt: a Flyout of two buttons shown at the first button, closed by Escape (light dismiss) at 1 s;
// focusmenu.txt: a MenuFlyout of two items shown at the first button, its first item invoked by Return at 1 s
// ("input ready: KEY" for the runner); focusremove.txt and focuscollapse.txt: a third button after the text box, the
// text box focused by code at 1 s and removed from the page's panel (or collapsed) at 2 s. Since 1.0.95.0 (BXAML-58
// review) focusflyoutback.txt, focusflyoutdismiss.txt, focusflyouthide.txt: the text box focused by code and the Flyout
// shown at 1 s, its first button focused by code at 2 s, then Escape, a click on the page outside it, or Hide.
#include "pch.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;
using namespace Windows::UI::Xaml::Controls;

static DispatcherTimer^ timer;
static ContentDialog^ dialog;
static int ticks;
static String^ name;

static int shows, closings;
static IAsyncOperation<ContentDialogResult>^ lastShown;

static void LogClosed(IAsyncOperation<ContentDialogResult>^ operation, AsyncStatus status, String^ what)
{
    String^ result = L"none";
    try { result = ((int)operation->GetResults()).ToString(); } catch (Exception^ e) { result = L"error " + e->HResult.ToString(); }
    Log(name + L" dialog closed: status " + ((int)status).ToString() + L", result " + result + what);
}

/* another dialog while this one may be open */
static void ShowOther(String^ when)
{
    auto other = ref new ContentDialog();
    other->Title = L"a second dialog";
    try
    {
        other->ShowAsync();
        Log(name + L" second dialog " + when + L": shown");
        other->Hide();
    }
    catch (Exception^ e) { Log(name + L" second dialog " + when + L": not shown, " + e->HResult.ToString()); }
}

/* the dialog shown; dialogagain shows it again from its first completed handler; dialoglate sets no handler until
   the dialog has closed */
static void ShowDialog()
{
    auto round = ++shows;
    IAsyncOperation<ContentDialogResult>^ shown;
    try { shown = dialog->ShowAsync(); }
    catch (Exception^ e)
    {
        Log(name + L" dialog " + round.ToString() + L" not shown: " + e->HResult.ToString());
        return;
    }
    Log(name + L" dialog " + round.ToString() + L" shown");
    lastShown = shown;
    if (name == L"focusdialoglate") return;
    shown->Completed = ref new AsyncOperationCompletedHandler<ContentDialogResult>([round](IAsyncOperation<ContentDialogResult>^ operation, AsyncStatus status)
    {
        String^ result = L"none";
        try { result = ((int)operation->GetResults()).ToString(); } catch (Exception^ e) { result = L"error " + e->HResult.ToString(); }
        Log(name + L" dialog closed: status " + ((int)status).ToString() + L", result " + result + (round > 1 ? L" (shown again)" : L""));
        if (round == 1 && name == L"focusdialogagain") ShowDialog();
    });
}

static String^ Describe(Object^ focused)
{
    auto element = dynamic_cast<FrameworkElement^>(focused);
    if (!element) return focused ? L"an element that is not a FrameworkElement" : L"nothing";
    auto control = dynamic_cast<Control^>(element);
    auto state = control ? control->FocusState : FocusState::Unfocused;
    return element->GetType()->FullName + L" '" + element->Name + L"'" +
        (state == FocusState::Keyboard ? L" by keyboard" : state == FocusState::Pointer ? L" by pointer" : state == FocusState::Programmatic ? L" by code" : L"");
}

static String^ Focused() { return Describe(Input::FocusManager::GetFocusedElement()); }

/* BXAML-50 (1.0.86.0): every focus change and window activation from the start, with the time since the session
   started, the Shift key's state and where the pointer is against the window */
static ULONGLONG started;

static String^ Since() { return (GetTickCount64() - started).ToString() + L" ms"; }

static String^ InputState()
{
    auto window = Windows::UI::Core::CoreWindow::GetForCurrentThread();
    if (!window) return L"no CoreWindow";
    auto shift = window->GetKeyState(Windows::System::VirtualKey::Shift);
    auto bounds = window->Bounds;
    auto pointer = window->PointerPosition;
    bool inside = pointer.X >= bounds.X && pointer.X < bounds.X + bounds.Width && pointer.Y >= bounds.Y && pointer.Y < bounds.Y + bounds.Height;
    return L"Shift " + (((int)shift & 1) ? L"down" : L"up") + L", pointer " + ((int)pointer.X).ToString() + L"," + ((int)pointer.Y).ToString() +
        (inside ? L" inside" : L" outside") + L" the window " + ((int)bounds.X).ToString() + L"," + ((int)bounds.Y).ToString() + L" " +
        ((int)bounds.Width).ToString() + L"x" + ((int)bounds.Height).ToString();
}

/* BXAML-51 (1.0.87.0): a focus change's CorrelationId as "change N", N in order of first sight; "change 0" for an empty
   one, "change ?" when it cannot be read (E_NOTIMPL under XamlShim 0.3.23) */
static std::vector<Guid> correlations;
static TextBox^ redirectBox;
static StackPanel^ pageRoot;
static TextBox^ pageBox;
static Flyout^ backFlyout;    /* flyoutback, flyoutdismiss, flyouthide (1.0.95.0) */
static Button^ backFlyoutOne;

/* reactivate: a second view shown standalone at 1 s, the main view shown again at 2 s */
static int mainViewId, otherViewId;
static Windows::UI::Core::CoreDispatcher^ mainDispatcher;
static Windows::UI::Core::CoreDispatcher^ otherDispatcher;

static void ShowOtherView()
{
    using namespace Windows::ApplicationModel::Core;
    using namespace Windows::UI::ViewManagement;
    try
    {
        mainViewId = ApplicationView::GetForCurrentView()->Id;
        mainDispatcher = Windows::UI::Core::CoreWindow::GetForCurrentThread()->Dispatcher;
        auto view = CoreApplication::CreateNewView();
        otherDispatcher = view->Dispatcher;
        auto made = otherDispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal, ref new Windows::UI::Core::DispatchedHandler([]()
        {
            auto text = ref new TextBlock();
            text->Text = L"another view";
            Window::Current->Content = text;
            Window::Current->Activate();
            otherViewId = ApplicationView::GetForCurrentView()->Id;
        }));
        made->Completed = ref new AsyncActionCompletedHandler([](IAsyncAction^, AsyncStatus status)
        {
            if (status != AsyncStatus::Completed) { Log(name + L" second view not made: status " + ((int)status).ToString()); return; }
            mainDispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal, ref new Windows::UI::Core::DispatchedHandler([]()
            {
                try
                {
                    auto shown = ApplicationViewSwitcher::TryShowAsStandaloneAsync(otherViewId);
                    Log(name + L" trace " + Since() + L": second view " + otherViewId.ToString() + L" shown standalone");
                    shown->Completed = ref new AsyncOperationCompletedHandler<bool>([](IAsyncOperation<bool>^ operation, AsyncStatus status)
                    {
                        String^ result = L"-";
                        try { result = operation->GetResults() ? L"true" : L"false"; } catch (Exception^ e) { result = L"error " + e->HResult.ToString(); }
                        Log(name + L" trace " + Since() + L": second view shown: status " + ((int)status).ToString() + L", " + result);
                    });
                }
                catch (Exception^ e) { Log(name + L" second view not shown: " + e->HResult.ToString()); }
            }));
        });
    }
    catch (Exception^ e) { Log(name + L" second view not made: " + e->HResult.ToString()); }
}

static void ShowMainViewAgain()
{
    using namespace Windows::UI::ViewManagement;
    if (!otherDispatcher || !otherViewId) { Log(name + L" no second view to come back from"); return; }
    otherDispatcher->RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal, ref new Windows::UI::Core::DispatchedHandler([]()
    {
        try
        {
            auto back = ApplicationViewSwitcher::SwitchAsync(mainViewId, otherViewId, ApplicationViewSwitchingOptions::ConsolidateViews);
            Log(name + L" trace " + Since() + L": switching back to the main view");
            back->Completed = ref new AsyncActionCompletedHandler([](IAsyncAction^, AsyncStatus status)
            {
                Log(name + L" trace " + Since() + L": switched back: status " + ((int)status).ToString());
            });
        }
        catch (Exception^ e) { Log(name + L" switch back failed: " + e->HResult.ToString()); }
    }));
}

static String^ Change(std::function<Guid()> read)
{
    Guid id;
    try { id = read(); }
    catch (Exception^ e) { return L"change ? (" + e->HResult.ToString() + L")"; }
    if (id == Guid()) return L"change 0";
    for (size_t i = 0; i < correlations.size(); i++)
        if (correlations[i] == id) return L"change " + (i + 1).ToString();
    correlations.push_back(id);
    return L"change " + correlations.size().ToString();
}

static void TraceFocus()
{
    started = GetTickCount64();
    Input::FocusManager::GotFocus += ref new EventHandler<Input::FocusManagerGotFocusEventArgs^>([](Object^, Input::FocusManagerGotFocusEventArgs^ args)
    {
        Log(name + L" trace " + Since() + L": got focus " + Describe(args->NewFocusedElement) + L", " + Change([args] { return args->CorrelationId; }) + L"; " + InputState());
    });
    Input::FocusManager::LostFocus += ref new EventHandler<Input::FocusManagerLostFocusEventArgs^>([](Object^, Input::FocusManagerLostFocusEventArgs^ args)
    {
        auto old = dynamic_cast<FrameworkElement^>(args->OldFocusedElement);
        Log(name + L" trace " + Since() + L": lost focus " + (old ? old->GetType()->FullName + L" '" + old->Name + L"'" : L"nothing") + L", " + Change([args] { return args->CorrelationId; }));
    });
    Window::Current->Activated += ref new Windows::UI::Xaml::WindowActivatedEventHandler([](Object^, Windows::UI::Core::WindowActivatedEventArgs^ args)
    {
        Log(name + L" trace " + Since() + L": window activated, state " + ((int)args->WindowActivationState).ToString() + L", focus " + Focused() + L"; " + InputState());
    });
}

bool XamlProbe::RunFocusSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    String^ kind = nullptr;
    for (auto k : { L"plain", L"dialog", L"popup", L"dialogtwo", L"dialogagain", L"dialogcancel", L"dialoglate", L"dialogrefuse", L"dialogpool", L"dialogdefer", L"plainrev", L"plaintwo", L"redirect", L"activated", L"reactivate", L"reactivateswap", L"reactivatedialog", L"dialogpair", L"dialogrestore", L"flyout", L"menu", L"remove", L"collapse", L"flyoutback", L"flyoutdismiss", L"flyouthide" })
        if (GetFileAttributesW((folder + L"\\focus" + ref new String(k) + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES) kind = ref new String(k);
    if (!kind) return false;
    name = L"focus" + kind;
    TraceFocus();

    /* plain: a button, then a text box; plainrev: the text box first; plaintwo: two buttons, no text box */
    auto root = ref new StackPanel();
    root->Margin = Thickness(20);
    auto button = ref new Button();
    button->Name = L"first";
    button->Content = L"first button";
    auto box = ref new TextBox();
    box->Name = L"box";
    box->Width = 200;
    box->HorizontalAlignment = HorizontalAlignment::Left;
    if (kind == L"plainrev")
    {
        root->Children->Append(box);
        root->Children->Append(button);
    }
    else if (kind == L"redirect")
    {
        /* redirect: first, second, box; LosingFocus redirects the focus by code at 1 s, GettingFocus cancels the one at 2 s */
        auto second = ref new Button();
        second->Name = L"second";
        second->Content = L"second button";
        root->Children->Append(button);
        root->Children->Append(second);
        root->Children->Append(box);
        redirectBox = box;
        root->LosingFocus += ref new TypedEventHandler<UIElement^, Input::LosingFocusEventArgs^>([second](UIElement^, Input::LosingFocusEventArgs^ args)
        {
            auto target = dynamic_cast<FrameworkElement^>(args->NewFocusedElement);
            String^ what = L"losing focus to " + (target ? L"'" + target->Name + L"'" : L"nothing") + L", " + Change([args] { return args->CorrelationId; });
            if (ticks == 1 && target && target->Name == L"box")
            {
                bool done = false;
                try { done = args->TrySetNewFocusedElement(second); what += done ? L": redirected to 'second'" : L": redirect refused"; }
                catch (Exception^ e) { what += L": redirect failed " + e->HResult.ToString(); }
            }
            Log(name + L" trace " + Since() + L": " + what);
        });
        root->GettingFocus += ref new TypedEventHandler<UIElement^, Input::GettingFocusEventArgs^>([](UIElement^, Input::GettingFocusEventArgs^ args)
        {
            auto target = dynamic_cast<FrameworkElement^>(args->NewFocusedElement);
            String^ what = L"getting focus " + (target ? L"'" + target->Name + L"'" : L"nothing") + L", " + Change([args] { return args->CorrelationId; });
            if (ticks == 2 && target && target->Name == L"box")
            {
                try { what += args->TryCancel() ? L": canceled" : L": cancel refused"; }
                catch (Exception^ e) { what += L": cancel failed " + e->HResult.ToString(); }
            }
            Log(name + L" trace " + Since() + L": " + what);
        });
    }
    else if (kind == L"plaintwo")
    {
        auto second = ref new Button();
        second->Name = L"second";
        second->Content = L"second button";
        root->Children->Append(button);
        root->Children->Append(second);
    }
    else
    {
        root->Children->Append(button);
        root->Children->Append(box);
        /* remove, collapse: a third button after the text box */
        if (kind == L"remove" || kind == L"collapse")
        {
            auto third = ref new Button();
            third->Name = L"third";
            third->Content = L"third button";
            root->Children->Append(third);
        }
    }
    pageRoot = root;
    pageBox = box;
    /* activated: the text box focused by code in the Activated handler, at the first activation (after the trace's) */
    if (kind == L"activated")
        Window::Current->Activated += ref new Windows::UI::Xaml::WindowActivatedEventHandler([box](Object^, Windows::UI::Core::WindowActivatedEventArgs^ args)
        {
            static bool once;
            if (once || args->WindowActivationState == Windows::UI::Core::CoreWindowActivationState::Deactivated) return;
            once = true;
            bool moved = box->Focus(FocusState::Programmatic);
            Log(name + L" focus to 'box' in Activated: " + (moved ? L"true" : L"false") + L", now " + Focused());
        });
    root->Loaded += ref new RoutedEventHandler([kind, root, box](Object^, RoutedEventArgs^)
    {
        if (kind == L"dialog" || kind == L"reactivatedialog" || kind == L"dialogtwo" || kind == L"dialogagain" || kind == L"dialogcancel" || kind == L"dialoglate" || kind == L"dialogrefuse" || kind == L"dialogpool" || kind == L"dialogdefer" || kind == L"dialogpair" || kind == L"dialogrestore")
        {
            /* dialogrestore: the page's text box focused before the dialog is shown */
            if (kind == L"dialogrestore")
            {
                bool moved = box->Focus(FocusState::Programmatic);
                Log(name + L" trace " + Since() + L": focus to 'box' before the dialog: " + (moved ? L"true" : L"false") + L", now " + Focused());
            }
            dialog = ref new ContentDialog();
            dialog->Title = L"a dialog at start";
            auto inner = ref new TextBox();
            inner->Name = L"dialogbox";
            if (kind == L"dialogpair")
            {
                /* dialogpair: the text box, then a button, in the dialog's content */
                auto pair = ref new StackPanel();
                auto after = ref new Button();
                after->Name = L"dialogbutton";
                after->Content = L"in the dialog";
                pair->Children->Append(inner);
                pair->Children->Append(after);
                dialog->Content = pair;
            }
            else
                dialog->Content = inner;
            dialog->PrimaryButtonText = L"OK";
            /* dialogcancel, dialogrefuse, dialogpool: the first close refused by the application */
            if (kind == L"dialogcancel" || kind == L"dialogrefuse" || kind == L"dialogpool")
                dialog->Closing += ref new TypedEventHandler<ContentDialog^, ContentDialogClosingEventArgs^>([](ContentDialog^, ContentDialogClosingEventArgs^ args)
                {
                    ++closings;
                    Log(name + L" closing " + closings.ToString() + (closings == 1 ? L": refused" : L": let close"));
                    if (closings == 1) args->Cancel = true;
                });
            /* dialogdefer: the close waits for a deferral completed a second later */
            if (kind == L"dialogdefer")
                dialog->Closing += ref new TypedEventHandler<ContentDialog^, ContentDialogClosingEventArgs^>([](ContentDialog^, ContentDialogClosingEventArgs^ args)
                {
                    ++closings;
                    Log(name + L" closing " + closings.ToString() + L": deferred");
                    auto deferral = args->GetDeferral();
                    auto later = ref new DispatcherTimer();
                    TimeSpan second;
                    second.Duration = 10000000;
                    later->Interval = second;
                    later->Tick += ref new EventHandler<Object^>([deferral, later](Object^, Object^)
                    {
                        later->Stop();
                        Log(name + L" deferral completed: status " + (lastShown ? ((int)lastShown->Status).ToString() : L"-"));
                        deferral->Complete();
                    });
                    later->Start();
                });
            ShowDialog();
            /* Windows: one dialog open at a time; a second, another object, is refused */
            if (kind == L"dialogtwo")
            {
                auto other = ref new ContentDialog();
                other->Title = L"a second dialog";
                try
                {
                    other->ShowAsync();
                    Log(name + L" second dialog shown");
                }
                catch (Exception^ e) { Log(name + L" second dialog not shown: " + e->HResult.ToString()); }
            }
        }
        else if (kind == L"flyout")
        {
            /* flyout: two buttons, shown at the first button; Escape closes it at 1 s */
            auto flyout = ref new Flyout();
            auto panel = ref new StackPanel();
            for (auto n : { L"flyoutone", L"flyouttwo" })
            {
                auto inner = ref new Button();
                inner->Name = ref new String(n);
                inner->Content = ref new String(n);
                panel->Children->Append(inner);
            }
            flyout->Content = panel;
            flyout->Opened += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": flyout opened, focus " + Focused()); });
            flyout->Closed += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": flyout closed, focus " + Focused()); });
            flyout->ShowAt(dynamic_cast<FrameworkElement^>(root->Children->GetAt(0)));
        }
        else if (kind == L"flyoutback" || kind == L"flyoutdismiss" || kind == L"flyouthide")
        {
            /* flyoutback, flyoutdismiss, flyouthide: the flyout of 'flyout', not shown yet; the timer focuses 'box', shows
               it, moves the focus into it and closes it */
            backFlyout = ref new Flyout();
            auto panel = ref new StackPanel();
            for (auto n : { L"flyoutone", L"flyouttwo" })
            {
                auto inner = ref new Button();
                inner->Name = ref new String(n);
                inner->Content = ref new String(n);
                panel->Children->Append(inner);
                if (!backFlyoutOne) backFlyoutOne = inner;
            }
            backFlyout->Content = panel;
            backFlyout->Opened += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": flyout opened, focus " + Focused()); });
            backFlyout->Closed += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": flyout closed, focus " + Focused()); });
        }
        else if (kind == L"menu")
        {
            /* menu: two items, shown at the first button; Return invokes the focused item at 1 s */
            auto menu = ref new MenuFlyout();
            for (auto n : { L"menuone", L"menutwo" })
            {
                auto item = ref new MenuFlyoutItem();
                item->Name = ref new String(n);
                item->Text = ref new String(n);
                item->Click += ref new RoutedEventHandler([](Object^ sender, RoutedEventArgs^)
                {
                    auto clicked = dynamic_cast<FrameworkElement^>(sender);
                    Log(name + L" trace " + Since() + L": item '" + (clicked ? clicked->Name : L"?") + L"' invoked, focus " + Focused());
                });
                menu->Items->Append(item);
            }
            menu->Opened += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": menu opened, focus " + Focused()); });
            menu->Closed += ref new EventHandler<Object^>([](Object^, Object^) { Log(name + L" trace " + Since() + L": menu closed, focus " + Focused()); });
            menu->ShowAt(dynamic_cast<FrameworkElement^>(root->Children->GetAt(0)));
        }
        else if (kind == L"popup")
        {
            auto popup = ref new Primitives::Popup();
            auto inner = ref new Button();
            inner->Name = L"popupbutton";
            inner->Content = L"in the popup";
            popup->Child = inner;
            popup->HorizontalOffset = 300;
            popup->VerticalOffset = 20;
            root->Children->Append(popup);
            popup->IsOpen = true;
        }
    });
    if (kind == L"reactivateswap")
    {
        /* reactivateswap (1.0.91.0, BXAML-54 review S1): an extended splash page (one button, 'splash') replaced by the
           plain layout at 0.5 s (Window.Current.Content set again), before the switch away and back */
        auto splash = ref new StackPanel();
        splash->Margin = Thickness(20);
        auto wait = ref new Button();
        wait->Name = L"splash";
        wait->Content = L"splash";
        splash->Children->Append(wait);
        Window::Current->Content = splash;
        auto swap = ref new DispatcherTimer();
        TimeSpan half;
        half.Duration = 5000000;
        swap->Interval = half;
        swap->Tick += ref new EventHandler<Object^>([swap, root](Object^, Object^)
        {
            swap->Stop();
            Window::Current->Content = root;
            Log(name + L" trace " + Since() + L": content replaced, focus " + Focused());
        });
        swap->Start();
    }
    else
        Window::Current->Content = root;
    Window::Current->Activate();
    Log(L"focus" + kind + L" start");

    timer = ref new DispatcherTimer();
    TimeSpan span;
    span.Duration = 10000000;
    timer->Interval = span;
    timer->Tick += ref new EventHandler<Object^>([](Object^, Object^)
    {
        /* dialogagain: the first dialog hidden after two seconds; its handler shows it again */
        if (++ticks == 2 && name == L"focusdialogagain") dialog->Hide();
        /* reactivate: away to a second view at 1 s, back at 2 s (the trace logs the activations and focus events) */
        bool reactivate = wcsncmp(name->Data(), L"focusreactivate", 15) == 0;
        if (ticks == 1 && reactivate) ShowOtherView();
        if (ticks == 2 && reactivate) ShowMainViewAgain();
        /* redirect: the code focuses the text box at 1 s (LosingFocus redirects it) and again at 2 s (GettingFocus cancels it) */
        if ((ticks == 1 || ticks == 2) && name == L"focusredirect")
        {
            /* 1.0.88.0: the text box kept, not found by FindName (code-created elements are in no name scope: 1.0.87.0's
               focus never ran) */
            bool moved = redirectBox && redirectBox->Focus(FocusState::Programmatic);
            Log(name + L" focus to 'box' by code at " + ticks.ToString() + L" s: " + (moved ? L"true" : L"false") + L", now " + Focused());
        }
        /* dialogcancel: the operation canceled while its Closing handler keeps the dialog open; a second dialog then */
        if (ticks == 2 && name == L"focusdialogcancel" && lastShown)
        {
            lastShown->Cancel();
            Log(name + L" canceled: status " + ((int)lastShown->Status).ToString());
            ShowOther(L"after the cancel");
        }
        /* dialogrefuse: the first Hide refused by the Closing handler; the one at 4 s closes it */
        if (ticks == 2 && name == L"focusdialogrefuse" && lastShown)
        {
            dialog->Hide();
            Log(name + L" hidden once: status " + ((int)lastShown->Status).ToString());
            ShowOther(L"after the refused hide");
        }
        /* dialogpool: the operation canceled from a thread pool task (a C++/WinRT application's way); a second dialog at 3 s */
        if (ticks == 2 && name == L"focusdialogpool" && lastShown)
        {
            auto operation = lastShown;
            Windows::System::Threading::ThreadPool::RunAsync(ref new Windows::System::Threading::WorkItemHandler([operation](IAsyncAction^)
            {
                try
                {
                    operation->Cancel();
                    Log(name + L" canceled from the pool: status " + ((int)operation->Status).ToString());
                }
                catch (Exception^ e) { Log(name + L" cancel from the pool failed: " + e->HResult.ToString()); }
            }));
        }
        if (ticks == 3 && name == L"focusdialogpool") ShowOther(L"after the pool's cancel");
        /* dialogdefer: Hide; the close completes when the deferral does, a second later */
        if (ticks == 2 && name == L"focusdialogdefer" && lastShown)
        {
            dialog->Hide();
            Log(name + L" hidden: status " + ((int)lastShown->Status).ToString());
        }
        /* flyout, menu: the runner's key at 1 s */
        if (ticks == 1 && name == L"focusflyout") Log(name + L" input ready: Escape");
        if (ticks == 1 && name == L"focusmenu") Log(name + L" input ready: Return");
        /* flyoutback, flyoutdismiss, flyouthide (1.0.95.0, BXAML-58 review): 'box' focused by code and the flyout shown
           at the first button at 1 s; at 2 s its first button focused by code, then Escape (flyoutback), a click on the
           page outside the flyout (flyoutdismiss) or Hide (flyouthide) */
        bool back = name == L"focusflyoutback" || name == L"focusflyoutdismiss" || name == L"focusflyouthide";
        if (ticks == 1 && back && backFlyout)
        {
            bool moved = pageBox->Focus(FocusState::Programmatic);
            Log(name + L" trace " + Since() + L": focus to 'box' by code: " + (moved ? L"true" : L"false") + L", now " + Focused());
            backFlyout->ShowAt(dynamic_cast<FrameworkElement^>(pageRoot->Children->GetAt(0)));
            Log(name + L" trace " + Since() + L": flyout shown, focus " + Focused());
        }
        if (ticks == 2 && back && backFlyoutOne)
        {
            bool moved = backFlyoutOne->Focus(FocusState::Programmatic);
            Log(name + L" trace " + Since() + L": focus to 'flyoutone' by code: " + (moved ? L"true" : L"false") + L", now " + Focused());
            if (name == L"focusflyoutback") Log(name + L" input ready: Escape");
            if (name == L"focusflyoutdismiss")
            {
                /* the page's bottom right corner, away from the flyout at the first button */
                auto bounds = Window::Current->Bounds;
                int x = (int)bounds.Width - 40, y = (int)bounds.Height - 40;
                Log(name + L" click ready at client " + x.ToString() + L"," + y.ToString() + L", screen " +
                    ((int)bounds.X + x).ToString() + L"," + ((int)bounds.Y + y).ToString());
            }
            if (name == L"focusflyouthide")
            {
                backFlyout->Hide();
                Log(name + L" trace " + Since() + L": hidden by code, focus " + Focused());
            }
        }
        /* remove, collapse: the text box focused at 1 s, taken out of the page at 2 s */
        if (ticks == 1 && (name == L"focusremove" || name == L"focuscollapse"))
        {
            bool moved = pageBox->Focus(FocusState::Programmatic);
            Log(name + L" trace " + Since() + L": focus to 'box' by code: " + (moved ? L"true" : L"false") + L", now " + Focused());
        }
        if (ticks == 2 && name == L"focusremove")
        {
            unsigned int at;
            if (pageRoot->Children->IndexOf(pageBox, &at)) pageRoot->Children->RemoveAt(at);
            Log(name + L" trace " + Since() + L": 'box' removed, focus " + Focused());
        }
        if (ticks == 2 && name == L"focuscollapse")
        {
            pageBox->Visibility = Visibility::Collapsed;
            Log(name + L" trace " + Since() + L": 'box' collapsed, focus " + Focused());
        }
        if (ticks == 3) Log(name + L" after 3 s: " + Focused());
        /* flyoutback, flyoutdismiss: the runner's input may come after 3 s */
        if (ticks == 4 && back) Log(name + L" after 4 s: " + Focused());
        if (ticks == 3 && (name == L"focusdialogcancel" || name == L"focusdialogrefuse" || name == L"focusdialogpool" || name == L"focusdialogdefer") && lastShown) Log(name + L" status after 3 s " + ((int)lastShown->Status).ToString());
        /* dialoglate: a handler set after the dialog closed: does it run within the assignment? */
        if (ticks == 5 && name == L"focusdialoglate" && lastShown)
        {
            static bool ran;
            lastShown->Completed = ref new AsyncOperationCompletedHandler<ContentDialogResult>([](IAsyncOperation<ContentDialogResult>^ operation, AsyncStatus status)
            {
                ran = true;
                LogClosed(operation, status, L" (handler set late)");
            });
            Log(name + L" late handler " + (ran ? L"ran within the assignment" : L"not run within the assignment"));
        }
        /* the dialog hidden a second before the end, so that its operation completes */
        if (ticks == 4 && dialog) dialog->Hide();
        if (ticks < 5) return;
        timer->Stop();
        Log(name + L" exit");
        Application::Current->Exit();
    });
    timer->Start();
    return true;
}
