// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// With LocalState\items.txt: the data contexts that the elements of an item template see while items are added, replaced
// and removed, in an ItemsControl ("plain"), a ListView ("listed") and a ContentPresenter alone ("single"). The page's
// own data context is the string "page"; an item's element should never see it.
#include "pch.h"
#include "ItemsPage.xaml.h"

using namespace XamlProbe;
using namespace Platform;
using namespace Windows::Foundation;
using namespace Windows::UI::Xaml;

static String^ Text(Object^ value)
{
    return value ? value->ToString() : L"null";
}

ItemsPage::ItemsPage() : ticks(0)
{
    InitializeComponent();
    items = ref new Platform::Collections::Vector<Object^>();
    DataContext = L"page";
    Plain1->ItemsSource = items;
    Listed1->ItemsSource = items;
    Loaded += ref new RoutedEventHandler([this](Object^, RoutedEventArgs^)
    {
        timer = ref new DispatcherTimer();
        TimeSpan span;
        span.Duration = 4000000;   /* short, so that Windows does not suspend a probe in the background first */
        timer->Interval = span;
        timer->Tick += ref new EventHandler<Object^>(this, &ItemsPage::Step);
        timer->Start();
    });
}

void ItemsPage::OnItem(FrameworkElement^ sender, DataContextChangedEventArgs^ e)
{
    Log(L"items " + Text(sender->Tag) + L" context " + Text(e->NewValue) + L", property " + Text(sender->DataContext) +
        L", text " + safe_cast<Controls::TextBlock^>(sender)->Text);
}

void ItemsPage::Step(Object^, Object^)
{
    switch (ticks++)
    {
    case 0: Log(L"items == append a"); items->Append(L"a"); break;
    case 1: Log(L"items == append b, c"); items->Append(L"b"); items->Append(L"c"); break;
    case 2: Log(L"items == remove a"); items->RemoveAt(0); break;
    case 3: Log(L"items == replace b with d"); items->SetAt(0, L"d"); break;
    case 4: Log(L"items == clear"); items->Clear(); break;
    case 5: Log(L"items == append e after clear"); items->Append(L"e"); break;
    case 6: Log(L"items == no source"); Plain1->ItemsSource = nullptr; Listed1->ItemsSource = nullptr; break;
    case 7: Log(L"items == single content x"); Single1->Content = L"x"; break;
    case 8: Log(L"items == single content null"); Single1->Content = nullptr; break;
    case 9: Log(L"items == single content y"); Single1->Content = L"y"; break;
    case 10: Log(L"items == single content cleared"); Single1->ClearValue(Controls::ContentPresenter::ContentProperty); break;
    default:
        timer->Stop();
        Log(L"items == exit");
        Application::Current->Exit();
        break;
    }
}

bool XamlProbe::RunItemsSession()
{
    auto path = Windows::Storage::ApplicationData::Current->LocalFolder->Path + L"\\items.txt";
    if (GetFileAttributesW(path->Data()) == INVALID_FILE_ATTRIBUTES) return false;
    Window::Current->Content = ref new ItemsPage();
    Window::Current->Activate();
    return true;
}
