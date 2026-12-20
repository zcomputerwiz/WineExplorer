// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
#pragma once
#include "ItemsPage.g.h"

namespace XamlProbe
{
    public ref class ItemsPage sealed
    {
    public:
        ItemsPage();
    private:
        void OnItem(Windows::UI::Xaml::FrameworkElement^ sender, Windows::UI::Xaml::DataContextChangedEventArgs^ e);
        void Step(Platform::Object^ sender, Platform::Object^ e);
        Windows::UI::Xaml::DispatcherTimer^ timer;
        Platform::Collections::Vector<Platform::Object^>^ items;
        int ticks;
    };
}
