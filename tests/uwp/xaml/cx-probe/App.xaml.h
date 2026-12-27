// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
#pragma once
#include "App.g.h"

namespace XamlProbe
{
    void Log(Platform::String^ line);
    Platform::String^ ResourcesSummary();
    void RunLaunchProbe(Windows::ApplicationModel::Activation::LaunchActivatedEventArgs^ e);
    void RunTitleBarProbe();
    bool RunItemsSession();             /* ItemsPage.xaml.cpp: the same */
    bool RunClickSession();             /* ClickProbe.cpp: the same */
    bool RunTileSession();              /* TileProbe.cpp: the same */
    bool RunBigSession();               /* BigProbe.cpp: the same */
    bool RunViewSession();              /* ViewProbe.cpp: the same */
    bool RunFocusSession();             /* FocusProbe.cpp: the same */
    bool RunGroupsSession();            /* GroupsPage.xaml.cpp: the same */
    bool RunStickySession();            /* StickyProbe.cpp: the same */
    bool RunLooksSession();             /* LooksProbe.cpp: the same */
    bool RunBoundSession();             /* BoundPage.xaml.cpp: the same */
    bool RunListSession();              /* ListProbe.cpp: the same */
    bool RunTitleBarSession();          /* TitleBarProbe.cpp: whether it ran instead of the pages */
    bool RunLayersSession();            /* LayersProbe.cpp: the same */
    void RunUserActivityProbe();
    extern bool MainPageDestroyed;      /* set by MainPage's destructor */

    ref class App sealed
    {
    public:
        App();
        virtual void OnLaunched(Windows::ApplicationModel::Activation::LaunchActivatedEventArgs^ e) override;
    private:
        void OnSuspending(Platform::Object^ sender, Windows::ApplicationModel::SuspendingEventArgs^ e);
        void OnResuming(Platform::Object^ sender, Platform::Object^ e);
    };
}
