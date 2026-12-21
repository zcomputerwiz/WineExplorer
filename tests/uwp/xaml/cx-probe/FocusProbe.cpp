// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\focusplain.txt, focusdialog.txt or focuspopup.txt: which element has the focus when a window opens (no
// input is made): a button and a text box alone, then with a ContentDialog shown or a Popup opened when the content has
// loaded. Logs the focused element after three seconds; ends after four. focusdialogtwo.txt: a second dialog shown
// while the first is open; focusdialogagain.txt: the dialog shown again from its first completed handler.
// focusplainrev.txt: the text box before the button; focusplaintwo.txt: two buttons, no text box (BXAML-50). Since
// 1.0.86.0 every focus session also traces each focus change and the window's activation ("trace N ms"), with Shift's
// state and the pointer's place against the window.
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

static void TraceFocus()
{
    started = GetTickCount64();
    Input::FocusManager::GotFocus += ref new EventHandler<Input::FocusManagerGotFocusEventArgs^>([](Object^, Input::FocusManagerGotFocusEventArgs^ args)
    {
        Log(name + L" trace " + Since() + L": got focus " + Describe(args->NewFocusedElement) + L"; " + InputState());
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
    for (auto k : { L"plain", L"dialog", L"popup", L"dialogtwo", L"dialogagain", L"dialogcancel", L"dialoglate", L"dialogrefuse", L"dialogpool", L"dialogdefer", L"plainrev", L"plaintwo" })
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
    }
    root->Loaded += ref new RoutedEventHandler([kind, root](Object^, RoutedEventArgs^)
    {
        if (kind == L"dialog" || kind == L"dialogtwo" || kind == L"dialogagain" || kind == L"dialogcancel" || kind == L"dialoglate" || kind == L"dialogrefuse" || kind == L"dialogpool" || kind == L"dialogdefer")
        {
            dialog = ref new ContentDialog();
            dialog->Title = L"a dialog at start";
            auto inner = ref new TextBox();
            inner->Name = L"dialogbox";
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
        if (ticks == 3) Log(name + L" after 3 s: " + Focused());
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
