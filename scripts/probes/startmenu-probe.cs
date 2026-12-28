// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * startmenu-probe: what the Start menu of Windows 10 and 11 looks like, in numbers
 *
 * Copyright (C) 2026 WineExplorer contributors
 *
 * For a lab machine only. It covers the screen with a window of one colour, opens Start, moves the mouse, presses keys, and writes
 * places, sizes and colours. It starts no program and changes no setting, except that "list" chooses the list view of all programs on
 * Windows 11. It takes no pictures. How to build and run it, and what the lines mean: docs/FLUENT_START_MENU.md, section 7.
 *
 *   startmenu-probe.exe FILE [anim] [edge] [tree] [focus] [hover] [menus] [list]      without a word: all of them
 */
using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Automation;
using System.Windows.Forms;

class StartMenuProbe
{
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] static extern void mouse_event(uint flags, int x, int y, int data, IntPtr extra);
    [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, IntPtr extra);

    const byte VK_TAB = 9, VK_RETURN = 13, VK_ESCAPE = 27, VK_END = 35, VK_HOME = 36, VK_UP = 38, VK_RIGHT = 39, VK_DOWN = 40, VK_LWIN = 0x5b;

    static StreamWriter log;
    static Bitmap screen;
    static double scale;
    static Rectangle menu;           /* the menu by its pixels: all that differs from the cover */
    static AutomationElement root;   /* the menu's window for UI Automation */
    static int lines;

    static int Scale(int value) { return (int)Math.Round(value * scale); }
    static string Text(Rectangle r) { return string.Format("{0},{1} {2}x{3}", r.Left, r.Top, r.Width, r.Height); }
    static void Write(string format, params object[] args) { log.WriteLine(args.Length == 0 ? format : string.Format(format, args)); log.Flush(); }

    static void Wait(int ms)
    {
        Stopwatch time = Stopwatch.StartNew();
        while (time.ElapsedMilliseconds < ms) { Application.DoEvents(); Thread.Sleep(5); }
    }

    static void Key(byte key) { keybd_event(key, 0, 0, IntPtr.Zero); Thread.Sleep(30); keybd_event(key, 0, 2, IntPtr.Zero); }
    static void MoveTo(int x, int y) { SetCursorPos(x - 2, y); mouse_event(1, 1, 0, 0, IntPtr.Zero); Wait(40); SetCursorPos(x, y); mouse_event(1, 1, 0, 0, IntPtr.Zero); }
    static void MoveTo(Rectangle r) { MoveTo(r.Left + r.Width / 2, r.Top + r.Height / 2); }
    static void Click(Rectangle r) { MoveTo(r); Wait(250); mouse_event(2, 0, 0, 0, IntPtr.Zero); Wait(50); mouse_event(4, 0, 0, 0, IntPtr.Zero); Wait(1300); }
    static void Away() { MoveTo(Screen.PrimaryScreen.Bounds.Width - 6, 6); Wait(400); }

    static void Shot()
    {
        using (Graphics g = Graphics.FromImage(screen)) g.CopyFromScreen(0, 0, 0, 0, screen.Size);
    }

    static string Color(int x, int y)
    {
        if (x < 0 || y < 0 || x >= screen.Width || y >= screen.Height) return "------";
        return (screen.GetPixel(x, y).ToArgb() & 0xffffff).ToString("X6");
    }

    /* runs of equal pixels along a line */
    static void Line(string what, int x, int y, int dx, int dy, int count)
    {
        StringBuilder text = new StringBuilder();
        string last = null;
        int run = 0;
        for (int i = 0; i <= count; i++)
        {
            string color = i < count ? Color(x + dx * i, y + dy * i) : null;
            if (color == last) { run++; continue; }
            if (last != null) text.Append(last).Append(run > 1 ? "x" + run : "").Append(' ');
            last = color; run = 1;
        }
        Write("  {0} from {1},{2}: {3}", what, x, y, text);
    }

    static string Get(Func<string> value) { try { return (value() ?? "").Replace('\n', ' ').Replace('\r', ' '); } catch { return "?"; } }
    static string Name(AutomationElement e) { return Get(() => e.Current.Name); }
    static string Kind(AutomationElement e) { return Get(() => e.Current.ControlType.ProgrammaticName.Replace("ControlType.", "")) + " " + Get(() => e.Current.ClassName); }

    static Rectangle Bounds(AutomationElement e)
    {
        try
        {
            System.Windows.Rect r = e.Current.BoundingRectangle;
            if (r.IsEmpty) return Rectangle.Empty;
            return Rectangle.FromLTRB((int)Math.Round(r.Left), (int)Math.Round(r.Top), (int)Math.Round(r.Right), (int)Math.Round(r.Bottom));
        }
        catch { return Rectangle.Empty; }
    }

    static AutomationElement Next(AutomationElement e, bool child)
    {
        try { return child ? TreeWalker.RawViewWalker.GetFirstChild(e) : TreeWalker.RawViewWalker.GetNextSibling(e); } catch { return null; }
    }

    /* elements that are scrolled out have no place and are left out */
    static void Tree(AutomationElement e, int depth, int max)
    {
        Rectangle r = Bounds(e);
        if (lines > max) return;
        if (r.Width > 0)
        {
            string name = Name(e);
            if (name.Length > 24) name = name.Substring(0, 24);
            lines++;
            Write("  {0}{1} \"{2}\" {3}", new string(' ', depth), Kind(e), name, Text(r));
        }
        for (AutomationElement c = Next(e, true); c != null; c = Next(c, false)) Tree(c, depth + 1, max);
    }

    static AutomationElement Find(AutomationElement e, Func<AutomationElement, bool> test)
    {
        try { if (test(e)) return e; } catch { }
        for (AutomationElement c = Next(e, true); c != null; c = Next(c, false))
        {
            AutomationElement found = Find(c, test);
            if (found != null) return found;
        }
        return null;
    }

    static AutomationElement Focused() { try { return AutomationElement.FocusedElement; } catch { return null; } }

    static AutomationElement Top(AutomationElement e, int levels)
    {
        for (int i = 0; i < levels; i++)
        {
            AutomationElement parent = null;
            try { parent = TreeWalker.RawViewWalker.GetParent(e); } catch { }
            if (parent == null || parent == AutomationElement.RootElement) break;
            e = parent;
        }
        return e;
    }

    static bool Cover(Color c) { return c.R - c.G > 60 && c.B - c.G > 60; }

    static void Open()
    {
        Key(VK_LWIN); Wait(2400);
        Shot();
        int left = screen.Width, top = screen.Height, right = 0, bottom = 0, limit = Screen.PrimaryScreen.WorkingArea.Bottom;
        for (int y = 0; y < limit; y += 2)
            for (int x = 0; x < screen.Width; x += 2)
                if (!Cover(screen.GetPixel(x, y))) { left = Math.Min(left, x); right = Math.Max(right, x + 1); top = Math.Min(top, y); bottom = Math.Max(bottom, y + 1); }
        menu = right > 0 ? Rectangle.FromLTRB(left, top, right + 1, bottom + 1) : Rectangle.Empty;
        Write("menu {0} (to 2 pixels)", Text(menu));
        /* on Windows 11 the search box has the focus first, and belongs to another window */
        Key(VK_TAB); Wait(500);
        AutomationElement focus = Focused();
        root = Top(focus, 40);
        Write("window {0} \"{1}\" {2}, focus {3} \"{4}\" {5}", Kind(root), Name(root), Text(Bounds(root)), Kind(focus), Name(focus), Text(Bounds(focus)));
    }

    static void Close() { Key(VK_ESCAPE); Wait(500); Key(VK_ESCAPE); Wait(700); Away(); }

    static void Edge()
    {
        int x = menu.Left + menu.Width / 2, y = menu.Top + menu.Height * 3 / 5;
        Shot();
        Line("left edge", menu.Left - 45, y, 1, 0, 60);
        Line("right edge", menu.Right - 15, y, 1, 0, 60);
        Line("upper edge", x, menu.Top - 45, 0, 1, 60);
        Line("lower edge", x, menu.Bottom - 14, 0, 1, 40);
        for (int i = 0; i < Scale(12); i++) Line("corner, row " + i, menu.Left - 3, menu.Top - 3 + i, 1, 0, Scale(16));
        Line("down, 24 from the left", menu.Left + Scale(24), menu.Top, 0, 1, menu.Height);
        Line("across, 24 from the bottom", menu.Left, menu.Bottom - Scale(24), 1, 0, menu.Width);
    }

    /* the upper edge of the menu over time, in a column of one pixel */
    static void Animation(string what, byte key)
    {
        int x = menu.Left + menu.Width / 2, height = Screen.PrimaryScreen.WorkingArea.Bottom, last = -2, steps = 0;
        string color = "";
        StringBuilder text = new StringBuilder();
        using (Bitmap column = new Bitmap(1, height, PixelFormat.Format32bppRgb))
        using (Graphics g = Graphics.FromImage(column))
        {
            Stopwatch time = Stopwatch.StartNew();
            Key(key);
            while (time.ElapsedMilliseconds < 1500)
            {
                Application.DoEvents();
                g.CopyFromScreen(x, 0, 0, 0, column.Size);
                int top = 0;
                while (top < height) { Color c = column.GetPixel(0, top); if (c.R < 250 || c.G > 5 || c.B < 250) break; top++; }
                string now = top < height ? (column.GetPixel(0, Math.Min(height - 1, top + Scale(50))).ToArgb() & 0xffffff).ToString("X6") : "closed";
                steps++;
                if (top == last && now == color) continue;
                text.AppendFormat("{0}ms {1} {2}; ", time.ElapsedMilliseconds, top, now);
                last = top; color = now;
            }
        }
        Write("animation {0}, {1} looks: {2}", what, steps, text);
    }

    static void Around(string what, Rectangle r)
    {
        Shot();
        Write("{0} {1}", what, Text(r));
        Line("left side", r.Left - 8, r.Top + r.Height / 2, 1, 0, 24);
        Line("upper side", r.Left + r.Width / 2, r.Top - 8, 0, 1, 24);
        Line("right side", r.Right - 8, r.Top + r.Height / 2, 1, 0, 16);
        Line("lower side", r.Left + r.Width / 2, r.Bottom - 8, 0, 1, 16);
    }

    static void Focus()
    {
        for (int i = 0; i < 7; i++)
        {
            AutomationElement e = Focused();
            if (e != null) Around(string.Format("tab {0}: {1} \"{2}\"", i, Kind(e), Name(e)), Bounds(e));
            Key(VK_TAB); Wait(500);
        }
        foreach (byte key in new byte[] { VK_DOWN, VK_DOWN, VK_RIGHT, VK_UP, VK_END, VK_HOME })
        {
            Key(key); Wait(400);
            AutomationElement e = Focused();
            if (e != null) Write("key {0}: {1} \"{2}\" {3}", key, Kind(e), Name(e), Text(Bounds(e)));
        }
    }

    static void Hover(string what, Func<AutomationElement, bool> test)
    {
        AutomationElement e = Find(root, q => menu.Contains(Bounds(q)) && Bounds(q).Width > 8 && test(q));
        if (e == null) { Write("no {0}", what); return; }
        MoveTo(Bounds(e)); Wait(900);
        Around("mouse over " + what + " \"" + Name(e) + "\"", Bounds(e));
        Away();
    }

    static bool IsUser(AutomationElement e) { return e.Current.ControlType != ControlType.List && e.Current.AutomationId.StartsWith("User"); }

    static void Hovers()
    {
        Hover("a pinned program", q => q.Current.ClassName == "GridViewItem" && Bounds(q).Height > Scale(60));
        Hover("a program in the list", q => (q.Current.ClassName == "ListViewItem" || q.Current.ClassName == "GridViewItem") && Bounds(q).Height < Scale(50) && Name(q).Length > 1);
        Hover("a letter", q => q.Current.ControlType == ControlType.Button && Name(q).Length == 1);
        Hover("the user", IsUser);
        Hover("the power button", q => q.Current.AutomationId == "PowerButton" || Name(q) == "Power");
        /* the scroll bar: the last pixels of the menu's middle while the mouse is there */
        MoveTo(menu.Right - Scale(6), menu.Top + menu.Height / 2); Wait(1200); Shot();
        Line("scroll bar", menu.Right - Scale(24), menu.Top + menu.Height / 2, 1, 0, Scale(24));
        Away();
    }

    static void Popup(string what, Func<AutomationElement, bool> test)
    {
        AutomationElement e = Find(root, test);
        if (e == null) { Write("no {0}", what); return; }
        Rectangle r = Bounds(e);
        Click(r);
        Write("menu of {0} \"{1}\" {2}", what, Name(e), Text(r));
        AutomationElement item = Focused();
        if (item == null) return;
        lines = 0;
        Tree(Top(item, 2), 0, 30);
        Shot();
        r = Bounds(item);
        Line("item, left side", r.Left - 14, r.Top + r.Height / 2, 1, 0, 26);
        Line("item, upwards", r.Left + r.Width / 2, r.Top - 18, 0, 1, 26);
        Key(VK_ESCAPE); Wait(700); Away();
    }

    static void List()
    {
        AutomationElement view = Find(root, q => q.Current.AutomationId == "ViewSelectionButton");
        if (view != null)
        {
            Click(Bounds(view));
            AutomationElement first = Focused(), last = null;   /* "List" is the last of the three */
            if (first != null) Find(Top(first, 1), q => { if (q.Current.ControlType == ControlType.MenuItem) last = q; return false; });
            if (last != null) Click(Bounds(last));
            Away();
        }
        Write("all programs");
        lines = 0; Tree(root, 0, 200);
        Hovers();
        AutomationElement letter = Find(root, q => q.Current.ControlType == ControlType.Button && Name(q).Length == 1 && menu.Contains(Bounds(q)));
        if (letter == null) { Write("no letter"); return; }
        Click(Bounds(letter)); Away();
        Write("after a click on the letter \"{0}\"", Name(letter));
        lines = 0; Tree(root, 0, 100);
    }

    [STAThread] static void Main(string[] args)
    {
        string parts = args.Length > 1 ? " " + string.Join(" ", args, 1, args.Length - 1) + " " : " anim edge tree focus hover menus list ";
        SetProcessDpiAwarenessContext((IntPtr)(-4));
        log = new StreamWriter(args[0]);
        Rectangle all = Screen.PrimaryScreen.Bounds;
        screen = new Bitmap(all.Width, all.Height, PixelFormat.Format32bppRgb);
        Form cover = new Form { FormBorderStyle = FormBorderStyle.None, BackColor = System.Drawing.Color.Magenta, StartPosition = FormStartPosition.Manual, Bounds = all, ShowInTaskbar = false };
        cover.Show(); cover.Activate(); Wait(900);
        scale = GetDpiForWindow(cover.Handle) / 96.0;
        Write("windows {0}, screen {1}x{2}, scale {3} %, work area {4}", Environment.OSVersion.Version, all.Width, all.Height, scale * 100, Text(Screen.PrimaryScreen.WorkingArea));
        try
        {
            Away(); Open();
            if (parts.Contains(" edge ")) Edge();
            if (parts.Contains(" tree ")) Tree(root, 0, 200);
            if (parts.Contains(" focus ")) Focus();
            Close();
            if (parts.Contains(" anim ")) for (int i = 0; i < 3; i++) { Animation("open", VK_LWIN); Wait(700); Animation("close", VK_ESCAPE); Wait(700); }
            if (parts.Contains(" hover ")) { Open(); Hovers(); Close(); }
            if (parts.Contains(" menus "))
            {
                Open();
                Popup("the user", IsUser);
                Close(); Open();
                Popup("the power button", q => q.Current.AutomationId == "PowerButton" || Name(q) == "Power");
                Close();
            }
            if (parts.Contains(" list ")) { Open(); List(); Close(); }
        }
        catch (Exception ex) { Write("error {0}", ex.ToString().Replace("\r\n", " | ")); }
        Key(VK_ESCAPE); Wait(300);
        Write("DONE");
        log.Close();
    }
}
