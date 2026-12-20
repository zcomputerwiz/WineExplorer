// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
#pragma once
#include "GroupsPage.g.h"

namespace XamlProbe
{
    [Windows::UI::Xaml::Data::Bindable]
    public ref class ProbeGroup sealed
    {
    public:
        property Platform::String^ Title;
        property Windows::Foundation::Collections::IObservableVector<Platform::Object^>^ Items;
    };

    [Windows::UI::Xaml::Data::Bindable]
    public ref class ProbeGroups sealed
    {
    public:
        property Platform::Object^ Groups;
    };

    public ref class GroupsPage sealed
    {
    public:
        GroupsPage();
    private:
        void Step(Platform::Object^ sender, Platform::Object^ e);
        void State(Platform::String^ what);
        void Anew(int a, int b, int c, int select);
        void MoreSteps();
        Platform::Object^ Group(Platform::String^ name, int count);
        Windows::Foundation::Collections::IObservableVector<Platform::Object^>^ ItemsOf(unsigned group);
        Windows::UI::Xaml::DispatcherTimer^ timer;
        Platform::Collections::Vector<Platform::Object^>^ groups;
        Windows::UI::Xaml::Data::CollectionViewSource^ source;
        int step;
        bool second, code, choose;      /* code: the second round, with a CollectionViewSource made in code */
        int again;      /* how often the application still replaces all groups when the selection changes */
    };
}
