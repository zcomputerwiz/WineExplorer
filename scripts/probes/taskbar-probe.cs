/*
 * taskbar-probe.cs: the taskbar and the Start menu of Windows 10 and 11 in numbers, for the Fluent taskbar (docs/FLUENT_TASKBAR.md)
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * taskbar-probe.exe OUT.txt light|dark [combined|labels] [PICTURES]
 *
 * For a lab machine only: it changes the colour mode and the taskbar's settings (put back at the end), moves the mouse, and presses
 * buttons, letting go of them somewhere else, so nothing is started. About a minute. OUT.txt ends with DONE.
 *   labels     every window has a button of its own, with its title, at the left; without it the buttons as they are set
 *   PICTURES   a folder for pictures of the whole screen, to look at. They stay on that machine; without it none are made.
 *
 * What it writes: the taskbar's place, its windows, and its elements as UI Automation gives them. Then for each state lines of pixels:
 * "row Y X0" and "col X Y0" with runs of colours, "EEEEEEx7" being 7 pixels of EEEEEE. Through a button: the row 8 pixels under
 * the bar's top, the row of the mark under a running program (7 pixels over the bar's lower edge) and a column near its left
 * end; and the darkest and the lightest colour in it ("ink"), which is that of its text or glyph. All scaled with the DPI.
 *
 * Build, on Windows (the compiler is part of it), one line; W is C:\Windows\Microsoft.NET\Framework64\v4.0.30319:
 *   %W%\csc.exe /target:winexe /platform:x64 /out:taskbar-probe.exe /r:%W%\WPF\UIAutomationClient.dll
 *       /r:%W%\WPF\UIAutomationTypes.dll /r:%W%\WPF\WindowsBase.dll taskbar-probe.cs
 */
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Automation;
using System.Windows.Forms;
using Microsoft.Win32;

static class TaskbarProbe
{
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] static extern void mouse_event(uint flags, int x, int y, uint data, IntPtr extra);
    [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr hwnd, EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll")] static extern bool FlashWindowEx(ref FLASHWINFO info);
    [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr wparam, string lparam, uint flags, uint timeout, out IntPtr result);
    delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential)] struct FLASHWINFO { public uint size; public IntPtr hwnd; public uint flags, count, timeout; }

    const string Personalize = @"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize";
    const string Advanced = @"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced";

    static StreamWriter log;
    static string pictures;
    static int shots, dpi = 96;
    static Rectangle taskbar;
    static Bitmap screen;

    static int Scale(int value) { return value * dpi / 96; }
    static string Text(Rectangle r) { return string.Format("{0},{1} {2}x{3}", r.Left, r.Top, r.Width, r.Height); }
    static Rectangle Bounds(IntPtr hwnd) { RECT r; GetWindowRect(hwnd, out r); return Rectangle.FromLTRB(r.left, r.top, r.right, r.bottom); }
    static Rectangle Bounds(AutomationElement e)
    {
        System.Windows.Rect r = e.Current.BoundingRectangle;
        return r.IsEmpty ? Rectangle.Empty : new Rectangle((int)r.Left, (int)r.Top, (int)r.Width, (int)r.Height);
    }
    static string ClassOf(IntPtr hwnd) { StringBuilder s = new StringBuilder(100); GetClassName(hwnd, s, 100); return s.ToString(); }

    static void Wait(int ms)
    {
        DateTime end = DateTime.Now.AddMilliseconds(ms);
        while (DateTime.Now < end) { Application.DoEvents(); Thread.Sleep(10); }
    }

    /* a picture of the screen, that the lines are read from */
    static void Shot(string name)
    {
        Rectangle all = Screen.PrimaryScreen.Bounds;
        if (screen == null) screen = new Bitmap(all.Width, all.Height, PixelFormat.Format32bppRgb);
        using (Graphics g = Graphics.FromImage(screen)) g.CopyFromScreen(0, 0, 0, 0, all.Size);
        log.WriteLine("state " + name);
        if (pictures != null) screen.Save(Path.Combine(pictures, string.Format("{0:00}-{1}.png", ++shots, name)), ImageFormat.Png);
    }
    static string Color(int x, int y) { return (screen.GetPixel(x, y).ToArgb() & 0xffffff).ToString("X6"); }
    static void Line(string what, int x, int y, int dx, int dy, int count)
    {
        StringBuilder s = new StringBuilder(); string last = null; int n = 0;
        for (int i = 0; i <= count; i++)
        {
            int px = x + i * dx, py = y + i * dy;
            string c = i < count && px >= 0 && py >= 0 && px < screen.Width && py < screen.Height ? Color(px, py) : null;
            if (c == last) { n++; continue; }
            if (last != null) s.Append(' ').Append(last).Append(n > 1 ? "x" + n : "");
            last = c; n = 1;
        }
        log.WriteLine("  {0} {1} {2} {3}:{4}", what, dx != 0 ? "row" : "col", dx != 0 ? y : x, dx != 0 ? x : y, s);
    }
    static void Ink(Rectangle r)
    {
        int low = 0xffffff, high = 0, lowest = 1000, highest = -1; r.Intersect(new Rectangle(0, 0, screen.Width, screen.Height));
        for (int y = r.Top; y < r.Bottom; y++) for (int x = r.Left; x < r.Right; x++)
        {
            Color c = screen.GetPixel(x, y); int sum = c.R + c.G + c.B;
            if (sum < lowest) { lowest = sum; low = c.ToArgb() & 0xffffff; }
            if (sum > highest) { highest = sum; high = c.ToArgb() & 0xffffff; }
        }
        log.WriteLine("  ink darkest {0:X6} lightest {1:X6}", low, high);
    }
    static void Button(Rectangle r)
    {
        Line("top", r.Left - 4, taskbar.Top + Scale(8), 1, 0, r.Width + 8);
        Line("mark", r.Left - 4, taskbar.Bottom - Scale(7), 1, 0, r.Width + 8);
        Line("side", r.Left + Scale(8), taskbar.Top - 2, 0, 1, taskbar.Height + 2);
        Ink(new Rectangle(r.Left + Scale(6), taskbar.Top + Scale(8), Math.Max(1, r.Width - Scale(12)), taskbar.Height - Scale(18)));
    }

    static void Tree(AutomationElement e, int depth, int max)
    {
        try
        {
            string name = (e.Current.Name ?? "").Replace("\r", " ").Replace("\n", " ");
            /* what the machine's user has pinned or runs is nobody's business: only the first word */
            if (name.IndexOf(' ') > 0 && depth > 2) name = name.Substring(0, name.IndexOf(' ')) + " ...";
            log.WriteLine("{0}{1} class={2} name=\"{3}\" {4}", new string(' ', 2 * depth), e.Current.ControlType.ProgrammaticName.Replace("ControlType.", ""),
                          e.Current.ClassName, name, Text(Bounds(e)));
        }
        catch (Exception x) { log.WriteLine("? " + x.GetType().Name); return; }
        if (depth >= max) return;
        try { foreach (AutomationElement c in e.FindAll(TreeScope.Children, Condition.TrueCondition)) Tree(c, depth + 1, max); }
        catch (Exception x) { log.WriteLine("? " + x.GetType().Name); }
    }
    static AutomationElement Find(AutomationElement root, params string[] names)
    {
        foreach (string name in names) try
        {
            foreach (AutomationElement e in root.FindAll(TreeScope.Descendants, Condition.TrueCondition)) try
            {
                string s = e.Current.Name ?? "";
                if ((e.Current.AutomationId == name || s.StartsWith(name, StringComparison.OrdinalIgnoreCase)) && !Bounds(e).IsEmpty &&
                    (e.Current.ControlType == ControlType.Button || e.Current.ControlType == ControlType.MenuItem)) return e;
            }
            catch (ElementNotAvailableException) { }
        }
        catch (ElementNotAvailableException) { }
        return null;
    }

    static void MoveTo(int x, int y) { SetCursorPos(x - 3, y); mouse_event(1, 1, 0, 0, IntPtr.Zero); Wait(60); SetCursorPos(x, y); mouse_event(1, 1, 0, 0, IntPtr.Zero); }
    static void MoveTo(Rectangle r) { MoveTo(r.Left + r.Width / 2, r.Top + r.Height / 2); }
    static void Away() { MoveTo(Screen.PrimaryScreen.Bounds.Width / 2, Screen.PrimaryScreen.Bounds.Height / 3); Wait(900); }
    static void Click() { Wait(150); mouse_event(2, 0, 0, 0, IntPtr.Zero); Wait(60); mouse_event(4, 0, 0, 0, IntPtr.Zero); Wait(300); }
    static void Key(byte key) { keybd_event(key, 0, 0, IntPtr.Zero); keybd_event(key, 0, 2, IntPtr.Zero); Wait(500); }
    static void Activate(Form f) { MoveTo(f.Left + f.Width / 2, f.Bottom - 20); Click(); log.WriteLine("active {0}: {1}", f.Text, Form.ActiveForm == f); }

    static void State(AutomationElement bar, string name, bool press, params string[] names)
    {
        AutomationElement e = Find(bar, names);
        if (e == null) { log.WriteLine("state {0}: no such button", name); return; }
        Rectangle r = Bounds(e);
        MoveTo(r); Wait(700); Shot(name + "-hover"); log.WriteLine("  at " + Text(r)); Button(r);
        if (press)
        {
            mouse_event(2, 0, 0, 0, IntPtr.Zero); Wait(300); Shot(name + "-pressed"); Button(r);
            Away(); mouse_event(4, 0, 0, 0, IntPtr.Zero); Wait(300);
        }
        Away();
    }

    static void Notify(string what)
    {
        IntPtr result;
        SendMessageTimeout(new IntPtr(0xffff), 0x1a, IntPtr.Zero, what, 2, 3000, out result); Wait(4500);
    }
    static void Put(string key, string name, object value)
    {
        if (value != null) { Registry.SetValue(key, name, value); return; }
        using (RegistryKey k = Registry.CurrentUser.OpenSubKey(key.Substring(key.IndexOf('\\') + 1), true)) if (k != null) k.DeleteValue(name, false);
    }

    static void Start(AutomationElement bar)
    {
        AutomationElement e = Find(bar, "StartButton", "Start");
        if (e == null) { log.WriteLine("no Start button"); return; }
        MoveTo(Bounds(e)); Click(); Away(); Wait(2500); Shot("start-menu"); Button(Bounds(e));

        Rectangle menu = Rectangle.Empty;
        EnumWindows(delegate(IntPtr h, IntPtr l)
        {
            if (IsWindowVisible(h) && ClassOf(h) == "Windows.UI.Core.CoreWindow") log.WriteLine("  core window " + Text(Bounds(h)));
            return true;
        }, IntPtr.Zero);
        /* its edges: where a line through the middle of what is over the Start button leaves the panel's colours */
        int x = Bounds(e).Left + Scale(40), y = taskbar.Top - Scale(60), left, right, top;
        Line("across", 0, y, 1, 0, Scale(900)); Line("up", x, 0, 0, 1, taskbar.Top); Line("up", Scale(24), 0, 0, 1, taskbar.Top);

        AutomationElement panel = null;
        try
        {
            panel = AutomationElement.FromPoint(new System.Windows.Point(x, y)); TreeWalker walk = TreeWalker.ControlViewWalker;
            for (AutomationElement p = walk.GetParent(panel); p != null && p != AutomationElement.RootElement; p = walk.GetParent(p)) panel = p;
            if (panel.Current.ClassName == "Progman" || panel.Current.ClassName == "WorkerW") panel = null; else Tree(panel, 0, 10);
        }
        catch (Exception ex) { log.WriteLine("? " + ex.GetType().Name); }
        if (panel == null)
        {
            /* Windows 11 does not show UI Automation what is in it: the fourth of eight pinned programs, a group of all programs, the user, the
             * power button, as they stand in a menu that has room, at the left (width 832, 12 pixels from the bar) */
            int bottom = taskbar.Top - Scale(12); top = bottom - Scale(864); left = Scale(12); right = left + Scale(832);
            Hover("start-pinned", left + Scale(368), top + Scale(166), 60); Hover("start-group", left + Scale(140), top + Scale(446), 90);
            Hover("start-user", left + Scale(102), bottom - Scale(32), 60); Hover("start-power", right - Scale(72), bottom - Scale(32), 40);
            Click(); Wait(1200); Shot("start-power-menu"); Line("across", right - Scale(260), bottom - Scale(80), 1, 0, Scale(260));
            Line("up", right - Scale(72), bottom - Scale(260), 0, 1, Scale(260));
        }
        else
        {
            foreach (string name in new[] { "Settings", "Power", "User", "Calculator" })
            {
                AutomationElement item = Find(panel, name); if (item == null) continue;
                Rectangle r = Bounds(item); menu = r; Hover("start-" + name.ToLower(), r.Left + r.Width / 2, r.Top + r.Height / 2, Math.Max(r.Width, r.Height));
            }
        }
        Key(0x1b); Key(0x1b); Away();
    }
    static void Hover(string name, int x, int y, int reach)
    {
        MoveTo(x, y); Wait(800); Shot(name + "-hover");
        Line("across", x - Scale(reach), y - Scale(12), 1, 0, 2 * Scale(reach)); Line("down", x - Scale(14), y - Scale(reach), 0, 1, 2 * Scale(reach));
    }

    static void Measure(bool labels)
    {
        IntPtr tray = FindWindow("Shell_TrayWnd", null);
        dpi = (int)GetDpiForWindow(tray); taskbar = Bounds(tray);
        log.WriteLine("windows {0} dpi {1} screen {2} work area {3}", Environment.OSVersion.Version, dpi, Text(Screen.PrimaryScreen.Bounds), Text(Screen.PrimaryScreen.WorkingArea));
        log.WriteLine("taskbar " + Text(taskbar));
        EnumChildWindows(tray, delegate(IntPtr h, IntPtr l) { log.WriteLine("  window {0} {1}{2}", ClassOf(h), Text(Bounds(h)), IsWindowVisible(h) ? "" : " hidden"); return true; }, IntPtr.Zero);

        string[] titles = { "Alpha window", "Beta window", "Gamma window", "Delta window with a title that is much too long for its button" };
        Form[] w = new Form[4];
        for (int i = 0; i < 4; i++)
        {
            w[i] = new Form(); w[i].Text = titles[i]; w[i].StartPosition = FormStartPosition.Manual;
            w[i].Bounds = new Rectangle(60 + i * (Screen.PrimaryScreen.Bounds.Width - 120) / 4, 80, 220, 140); w[i].Show(); Wait(300);
        }
        Wait(1500); foreach (Form f in w) Activate(f);
        w[2].WindowState = FormWindowState.Minimized; Wait(500); Activate(w[1]); Away();

        AutomationElement bar = AutomationElement.FromHandle(tray), e; Tree(bar, 0, 7);
        Shot("rest");
        Line("bar", taskbar.Left + 2, taskbar.Top - 2, 0, 1, taskbar.Height + 2);
        foreach (string name in new[] { "Alpha", "Beta", "Delta", "Clock", "taskbar-probe" })
            if ((e = Find(bar, name)) != null) { log.WriteLine("  " + name + " at " + Text(Bounds(e))); Button(Bounds(e)); }
        State(bar, "start", true, "StartButton", "Start");
        if (labels)
        {
            State(bar, "inactive", true, "Alpha"); Activate(w[1]); Away();
            State(bar, "active", true, "Beta"); State(bar, "minimized", false, "Gamma");
        }
        else State(bar, "programs", true, "taskbar-probe");
        State(bar, "pinned", false, "File Explorer"); State(bar, "clock", true, "Clock"); State(bar, "chevron", false, "Show Hidden", "Notification Chevron");
        State(bar, "show-desktop", false, "Show Desktop");
        Activate(w[1]); Away();
        FLASHWINFO flash = new FLASHWINFO(); flash.size = (uint)Marshal.SizeOf(typeof(FLASHWINFO)); flash.hwnd = w[0].Handle; flash.flags = 2; flash.count = 4;
        FlashWindowEx(ref flash);
        e = Find(bar, labels ? "Alpha" : "taskbar-probe");
        if (e != null)
        {
            Rectangle r = Bounds(e); DateTime begun = DateTime.Now;
            for (int i = 0; i < 40; i++)
            {
                Shot("flash"); log.WriteLine("  {0} ms {1}", (int)(DateTime.Now - begun).TotalMilliseconds, Color(r.Left + Scale(8), taskbar.Top + Scale(10))); Wait(60);
            }
            Wait(2000); Shot("flashed"); Button(r); State(bar, "flashed", false, labels ? "Alpha" : "taskbar-probe");
        }
        Activate(w[0]); Activate(w[1]); Away();
        Start(bar);
    }

    [STAThread] static void Main(string[] args)
    {
        SetProcessDpiAwarenessContext(new IntPtr(-4));
        log = new StreamWriter(args[0]);
        bool light = args[1] == "light", labels = args.Length > 2 && args[2] == "labels";
        if (args.Length > 3) pictures = args[3];
        object system = Registry.GetValue(Personalize, "SystemUsesLightTheme", null), apps = Registry.GetValue(Personalize, "AppsUseLightTheme", null);
        object combine = Registry.GetValue(Advanced, "TaskbarGlomLevel", null), place = Registry.GetValue(Advanced, "TaskbarAl", null);
        try
        {
            Put(Personalize, "SystemUsesLightTheme", light ? 1 : 0); Put(Personalize, "AppsUseLightTheme", light ? 1 : 0); Notify("ImmersiveColorSet");
            if (labels) { Put(Advanced, "TaskbarGlomLevel", 2); Put(Advanced, "TaskbarAl", 0); Notify("TraySettings"); }
            Measure(labels);
        }
        catch (Exception x) { log.WriteLine("stopped: " + x); }
        Put(Personalize, "SystemUsesLightTheme", system); Put(Personalize, "AppsUseLightTheme", apps); Notify("ImmersiveColorSet");
        if (labels) { Put(Advanced, "TaskbarGlomLevel", combine); Put(Advanced, "TaskbarAl", place); Notify("TraySettings"); }
        log.WriteLine("DONE"); log.Close();
    }
}
