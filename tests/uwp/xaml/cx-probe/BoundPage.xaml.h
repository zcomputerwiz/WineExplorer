// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
#pragma once
#include "BoundPage.g.h"

namespace XamlProbe
{
    /* the page's data context; a set property is always announced, also with the value it had */
    [Windows::UI::Xaml::Data::Bindable]
    public ref class BoundLists sealed : Windows::UI::Xaml::Data::INotifyPropertyChanged
    {
    public:
        virtual event Windows::UI::Xaml::Data::PropertyChangedEventHandler^ PropertyChanged;
        property Platform::Object^ View { Platform::Object^ get() { return view; } void set(Platform::Object^ v) { view = v; Changed("View"); } }
        property Platform::Object^ Items { Platform::Object^ get() { return items; } void set(Platform::Object^ v) { items = v; Changed("Items"); } }
    private:
        void Changed(Platform::String^ name) { PropertyChanged(this, ref new Windows::UI::Xaml::Data::PropertyChangedEventArgs(name)); }
        Platform::Object^ view;
        Platform::Object^ items;
    };

    public ref class BoundPage sealed
    {
    public:
        BoundPage();
    private:
        void Step(Platform::Object^ sender, Platform::Object^ e);
        void Do();
        void State(Platform::String^ what);
        Windows::UI::Xaml::Data::ICollectionView^ Anew(int a, int b, int c);
        Windows::UI::Xaml::DispatcherTimer^ timer;
        Platform::Collections::Vector<Platform::Object^>^ groups;
        Platform::Collections::Vector<Platform::Object^>^ items;
        BoundLists^ lists;
        Windows::UI::Xaml::DependencyObject^ row;       /* of the selected item, before the step */
        int step;
        bool second;
        bool first;             /* it selects index 0 then */
        bool again;             /* the application selects index 4 when the selection is cleared */
    };
}
