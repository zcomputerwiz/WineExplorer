// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\focusplain.txt, focusdialog.txt or focuspopup.txt: which element has the focus when a window opens (no
// input is made): a button and a text box alone, then with a ContentDialog shown or a Popup opened when the content has
// loaded. Logs the focused element after three seconds; ends after four.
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

static String^ Focused()
{
    auto element = dynamic_cast<FrameworkElement^>(Input::FocusManager::GetFocusedElement());
    if (!element) return L"nothing";
    auto control = dynamic_cast<Control^>(element);
    auto state = control ? control->FocusState : FocusState::Unfocused;
    return element->GetType()->FullName + L" '" + element->Name + L"'" +
        (state == FocusState::Keyboard ? L" by keyboard" : state == FocusState::Pointer ? L" by pointer" : state == FocusState::Programmatic ? L" by code" : L"");
}

bool XamlProbe::RunFocusSession()
{
    auto folder = Windows::Storage::ApplicationData::Current->LocalFolder->Path;
    String^ kind = nullptr;
    for (auto k : { L"plain", L"dialog", L"popup" })
        if (GetFileAttributesW((folder + L"\\focus" + ref new String(k) + L".txt")->Data()) != INVALID_FILE_ATTRIBUTES) kind = ref new String(k);
    if (!kind) return false;
    name = L"focus" + kind;

    auto root = ref new StackPanel();
    root->Margin = Thickness(20);
    auto button = ref new Button();
    button->Name = L"first";
    button->Content = L"first button";
    auto box = ref new TextBox();
    box->Name = L"box";
    box->Width = 200;
    box->HorizontalAlignment = HorizontalAlignment::Left;
    root->Children->Append(button);
    root->Children->Append(box);
    root->Loaded += ref new RoutedEventHandler([kind, root](Object^, RoutedEventArgs^)
    {
        if (kind == L"dialog")
        {
            dialog = ref new ContentDialog();
            dialog->Title = L"a dialog at start";
            auto inner = ref new TextBox();
            inner->Name = L"dialogbox";
            dialog->Content = inner;
            dialog->PrimaryButtonText = L"OK";
            auto shown = dialog->ShowAsync();
            shown->Completed = ref new AsyncOperationCompletedHandler<ContentDialogResult>([](IAsyncOperation<ContentDialogResult>^ operation, AsyncStatus status)
            {
                String^ result = L"none";
                try { result = ((int)operation->GetResults()).ToString(); } catch (Exception^ e) { result = L"error " + e->HResult.ToString(); }
                Log(name + L" dialog closed: status " + ((int)status).ToString() + L", result " + result);
            });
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
        if (++ticks == 3) Log(name + L" after 3 s: " + Focused());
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
