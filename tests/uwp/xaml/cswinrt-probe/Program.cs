// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// A UWP application in C# over C#/WinRT (.NET 10, Native AOT, UseUwp), as the Microsoft Store is built: what its projections ask
// of Windows.UI.Xaml that C++ applications do not. No XAML files; each question is one line "facts ..." in
// LocalState\xamlprobe.txt, then the program closes. With LocalState\stay.txt it keeps its window open instead.
using System;
using System.Collections.Generic;
using System.IO;
using Windows.ApplicationModel.Activation;
using Windows.Storage;
using Windows.UI.Xaml;
using Windows.UI.Xaml.Controls;
using Windows.UI.Xaml.Media;

namespace CsProbe;

public sealed partial class Trigger : StateTriggerBase
{
    public void Set(bool on) => SetActive(on);
}

public sealed partial class Items : DependencyObjectCollection { }

public sealed partial class Holder : DependencyObject
{
    public static readonly DependencyProperty NumberProperty =
        DependencyProperty.Register("Number", typeof(int), typeof(Holder), new PropertyMetadata(7, (d, e) => App.Log($"facts property changed {e.OldValue} to {e.NewValue}")));
    public int Number { get => (int)GetValue(NumberProperty); set => SetValue(NumberProperty, value); }
}

public sealed partial class App : Application
{
    static readonly string log = Path.Combine(ApplicationData.Current.LocalFolder.Path, "xamlprobe.txt");

    public static void Log(string line) => File.AppendAllText(log, line + "\r\n");

    static void Ask(string what, Func<object?> question)
    {
        try { Log($"facts {what}: {question() ?? "null"}"); }
        catch (Exception e) { Log($"facts {what}: {e.GetType().Name} {e.HResult:x8} {e.Message.Split('\r', '\n')[0]}"); }
    }

    public App()
    {
        Log("facts application made");
        Ask("unhandled exception event", () => { UnhandledException += (s, e) => { Log($"facts unhandled {e.Exception.HResult:x8}"); }; return "subscribed"; });
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        Log("facts launched");
        Ask("PropertyMetadata not derived from", () => new PropertyMetadata(5).DefaultValue);
        Ask("Grid not derived from", () => { var g = new Grid(); g.Children.Add(new Border()); return g.Children.Count; });
        Ask("Button not derived from", () => new Button { Content = "x" }.Content);
        Ask("dependency property", () => { var h = new Holder(); int was = h.Number; h.Number = 8; return $"{was} {h.Number}"; });
        Ask("Thickness as a value", () => { var b = new Border(); b.SetValue(Border.PaddingProperty, new Thickness(1, 2, 3, 4)); return b.GetValue(Border.PaddingProperty); });
        Ask("collection not derived from", () => { var c = new DependencyObjectCollection(); c.Add(new Border()); return c.Count; });
        Ask("collection derived from", () =>
        {
            var c = new Items();
            int raised = 0;
            c.VectorChanged += (s, e) => raised++;
            c.Add(new Border());
            c.Add(new Button());
            c.RemoveAt(0);
            return $"{c.Count} left, {(c[0] is Button ? "a Button" : c[0]?.GetType().Name)}, VectorChanged {raised} times";
        });
        Ask("state trigger", () =>
        {
            var state = new VisualState();
            var t = new Trigger();
            state.StateTriggers.Add(t);
            t.Set(true);
            return state.StateTriggers.Count;
        });
        Ask("open popups", () => VisualTreeHelper.GetOpenPopups(Window.Current).Count);
        Ask("setting to null", () =>
        {
            var v = ApplicationData.Current.LocalSettings.Values;
            v["facts"] = 1;
            v["facts"] = null;
            return v.ContainsKey("facts");
        });
        var text = new TextBlock { Text = "C#/WinRT", FontSize = 40, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        var root = new Grid { Background = new SolidColorBrush(Windows.UI.Colors.SteelBlue) };
        root.Children.Add(text);
        Ask("content", () => { Window.Current.Content = root; Window.Current.Activate(); return Window.Current.Content == root; });
        var timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(3) };
        timer.Tick += (s, e) =>
        {
            timer.Stop();
            Ask("text drawn", () => text.ActualWidth > 100);
            Log("facts exit");
            if (!File.Exists(Path.Combine(ApplicationData.Current.LocalFolder.Path, "stay.txt"))) Exit();
        };
        timer.Start();
    }

    static void Main() => Start(p => _ = new App());
}
