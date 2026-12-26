using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public sealed class TestFrame
{
    public int Width;
    public int Height;
    public byte[] Pixels;
}

public sealed class TestWindow
{
    public long Handle;
    public int Id;
    public string Class;
    public string Text;
    public bool Visible;
    public bool Enabled;
    public int[] Rectangle;
}

public static class TestDesktop
{
    // Read the level and lock state from the aligned WTSINFOEXW prefix.
    [StructLayout(LayoutKind.Explicit)]
    private struct WTSINFOEX
    {
        [FieldOffset(0)] public uint Level;
        [FieldOffset(16)] public int SessionFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct RECT
    {
        public int Left, Top, Right, Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT
    {
        public int X, Y;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct GUITHREADINFO
    {
        public uint Size, Flags;
        public IntPtr Active, Focus, Capture, MenuOwner, MoveSize, Caret;
        public RECT CaretRect;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BITMAPINFO
    {
        public uint Size;
        public int Width, Height;
        public ushort Planes, BitCount;
        public uint Compression, SizeImage;
        public int XPelsPerMeter, YPelsPerMeter;
        public uint ClrUsed, ClrImportant;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MOUSEINPUT
    {
        public int X, Y;
        public uint Data, Flags, Time;
        public IntPtr ExtraInfo;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct KEYBDINPUT
    {
        public ushort Key, Scan;
        public uint Flags, Time;
        public IntPtr ExtraInfo;
    }

    [StructLayout(LayoutKind.Explicit)]
    private struct INPUTDATA
    {
        [FieldOffset(0)] public MOUSEINPUT Mouse;
        [FieldOffset(0)] public KEYBDINPUT Keyboard;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct INPUT
    {
        public uint Type;
        public INPUTDATA Data;
    }

    private delegate bool EnumProc(IntPtr window, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr root,
        EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr window,
        StringBuilder text, int size);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetWindowText(IntPtr window,
        StringBuilder text, int size);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsChild(IntPtr root, IntPtr child);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] private static extern IntPtr GetAncestor(IntPtr window, uint flags);
    [DllImport("user32.dll")] private static extern IntPtr WindowFromPoint(POINT point);
    [DllImport("user32.dll")] private static extern bool AttachThreadInput(uint thread, uint other, bool attach);
    [DllImport("kernel32.dll")] private static extern uint GetCurrentThreadId();
    [DllImport("user32.dll", SetLastError = true)] private static extern bool GetCursorPos(out POINT point);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll", SetLastError = true)] private static extern uint SendInput(uint count,
        INPUT[] inputs, int size);
    [DllImport("user32.dll")] public static extern IntPtr SetCapture(IntPtr window);
    [DllImport("user32.dll")] public static extern bool ReleaseCapture();
    [DllImport("user32.dll")] private static extern uint GetGuiResources(IntPtr process, uint flags);
    [DllImport("user32.dll")] private static extern bool GetGUIThreadInfo(uint thread, ref GUITHREADINFO info);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool GetClientRect(IntPtr window,
        out RECT rect);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out RECT rect);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(IntPtr window, ref POINT point);
    [DllImport("user32.dll")] private static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern IntPtr OpenInputDesktop(uint flags, bool inherit, uint access);
    [DllImport("user32.dll")] private static extern bool CloseDesktop(IntPtr desktop);
    [DllImport("wtsapi32.dll", CharSet = CharSet.Unicode)] private static extern bool WTSQuerySessionInformation(
        IntPtr server, int session, int informationClass, out IntPtr information, out int size);
    [DllImport("wtsapi32.dll")] private static extern void WTSFreeMemory(IntPtr memory);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", SetLastError = true)] private static extern IntPtr SendMessageTimeout(IntPtr window,
        uint message, IntPtr wp, IntPtr lp, uint flags, uint timeout, out UIntPtr result);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr SendMessageTimeout(IntPtr window,
        uint message, IntPtr wp, string lp, uint flags, uint timeout, out UIntPtr result);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr SendMessageTimeout(IntPtr window,
        uint message, IntPtr wp, StringBuilder lp, uint flags, uint timeout, out UIntPtr result);
    [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr window, IntPtr after,
        int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int command);
    [DllImport("user32.dll")] private static extern bool RedrawWindow(IntPtr window,
        IntPtr rect, IntPtr region, uint flags);
    [DllImport("user32.dll", EntryPoint = "RedrawWindow")] private static extern bool RedrawRect(IntPtr window,
        ref RECT rect, IntPtr region, uint flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr CreateWindowEx(uint exStyle,
        string className, string text, uint style, int x, int y, int width, int height,
        IntPtr parent, IntPtr menu, IntPtr instance, IntPtr parameter);
    [DllImport("user32.dll")] public static extern bool DestroyWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern bool UpdateWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr window);
    [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr window, IntPtr dc);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu, int position);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr menu, int position);
    [DllImport("user32.dll")] public static extern uint GetMenuState(IntPtr menu, uint id, uint flags);
    [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int width, int height);
    [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool BitBlt(IntPtr dest, int x, int y, int width, int height,
        IntPtr source, int sx, int sy, uint operation);
    [DllImport("gdi32.dll")] private static extern int GetDIBits(IntPtr dc, IntPtr bitmap, uint first,
        uint lines, byte[] pixels, ref BITMAPINFO info, uint usage);
    [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr dc);
    [DllImport("dwmapi.dll")] private static extern int DwmFlush();
    [DllImport("user32.dll")] private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll", EntryPoint = "SystemParametersInfoW", SetLastError = true)]
    private static extern bool GetSystemParameter(uint action, uint parameter, out int value, uint flags);
    [DllImport("user32.dll", EntryPoint = "SystemParametersInfoW", SetLastError = true)]
    private static extern bool SetSystemParameter(uint action, uint parameter, IntPtr value, uint flags);

    // Preserve the caller's input and DPI context around desktop scenarios.
    public static IntPtr DpiContext(IntPtr context) => SetThreadDpiAwarenessContext(context);
    public static uint GdiObjects(IntPtr process) => GetGuiResources(process, 0);

    // Change the Windows animation setting for this logon session and return its previous value.
    public static bool ClientAreaAnimation(bool enable)
    {
        if (!GetSystemParameter(0x1042, 0, out int previous, 0) ||
            !SetSystemParameter(0x1043, 0, (IntPtr)(enable ? 1 : 0), 0))
            throw new Win32Exception(Marshal.GetLastWin32Error());
        return previous != 0;
    }

    public static int[] CursorPosition()
    {
        return GetCursorPos(out POINT point) ? new[] { point.X, point.Y } :
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static void MoveCursor(int x, int y)
    {
        // A cursor that is clipped or moved by hand cannot be placed; say so instead of failing later elsewhere
        if (!SetCursorPos(x, y)) throw new Win32Exception(Marshal.GetLastWin32Error());
        int[] actual = CursorPosition();
        if (actual[0] != x || actual[1] != y)
            throw new InvalidOperationException("The real cursor did not reach " + x + "," + y + ", it is at " +
                actual[0] + "," + actual[1] + ".");
    }

    public static IntPtr TransferCapture(IntPtr currentOwner, IntPtr window)
    {
        // Share input queues only while another owned window takes native capture.
        uint current = GetCurrentThreadId();
        uint target = GetWindowThreadProcessId(currentOwner, out _);
        bool attached = target != current && AttachThreadInput(current, target, true);
        if (target != current && !attached)
            throw new Win32Exception(Marshal.GetLastWin32Error());
        try { return SetCapture(window); }
        finally { if (attached) AttachThreadInput(current, target, false); }
    }

    public static void ParkCursor(IntPtr window)
    {
        int[] rect = Rectangle(window);
        MoveCursor(rect[0] + 20, rect[1] + 10);
    }

    public static bool HasInputDesktop()
    {
        IntPtr desktop = OpenInputDesktop(0, false, 1);
        if (desktop == IntPtr.Zero) return false;
        IntPtr information = IntPtr.Zero;
        try
        {
            // A lock screen can share the input desktop, so require an unlocked session too.
            if (!WTSQuerySessionInformation(IntPtr.Zero, -1, 25, out information, out int size) ||
                size < Marshal.SizeOf<WTSINFOEX>()) return false;
            var session = Marshal.PtrToStructure<WTSINFOEX>(information);
            return session.Level == 1 && session.SessionFlags == 1;
        }
        finally
        {
            if (information != IntPtr.Zero) WTSFreeMemory(information);
            CloseDesktop(desktop);
        }
    }

    public static IntPtr Message(IntPtr window, uint message, long wp = 0, long lp = 0)
    {
        // Bound cross-process calls so a hung receiver cannot strand the harness.
        if (!IsWindow(window)) throw new InvalidOperationException("Window no longer exists.");
        if (SendMessageTimeout(window, message, (IntPtr)wp, (IntPtr)lp, 0x22, 3000, out UIntPtr result) == IntPtr.Zero)
            throw new TimeoutException("Window did not respond to message 0x" + message.ToString("X"));
        return (IntPtr)unchecked((long)result.ToUInt64());
    }

    public static void SetText(IntPtr window, string text)
    {
        if (SendMessageTimeout(window, 0x000C, IntPtr.Zero, text, 0x22, 3000, out _) == IntPtr.Zero)
            throw new TimeoutException("Window did not accept text.");
    }

    public static string Text(IntPtr window)
    {
        var text = new StringBuilder(8192);
        GetWindowText(window, text, text.Capacity);
        return text.ToString();
    }

    public static string ControlText(IntPtr window)
    {
        var text = new StringBuilder(8192);
        if (SendMessageTimeout(window, 0x000D, (IntPtr)text.Capacity, text, 0x22, 3000, out _) == IntPtr.Zero)
            throw new TimeoutException("Control did not return its text.");
        return text.ToString();
    }

    public static string Class(IntPtr window)
    {
        var text = new StringBuilder(256);
        GetClassName(window, text, text.Capacity);
        return text.ToString();
    }

    public static IntPtr[] Windows(int processId)
    {
        var windows = new List<IntPtr>();
        EnumWindows((window, _) =>
        {
            GetWindowThreadProcessId(window, out uint pid);
            if (pid == processId) windows.Add(window);
            return true;
        }, IntPtr.Zero);
        return windows.ToArray();
    }

    public static IntPtr[] Children(IntPtr root)
    {
        var windows = new List<IntPtr>();
        EnumChildWindows(root, (window, _) => { windows.Add(window); return true; }, IntPtr.Zero);
        return windows.ToArray();
    }

    public static TestWindow[] Describe(IntPtr root)
    {
        var windows = new List<IntPtr>(Children(root));
        windows.Insert(0, root);
        return windows.ConvertAll(window => new TestWindow
        {
            Handle = window.ToInt64(), Id = GetDlgCtrlID(window), Class = Class(window), Text = Text(window),
            Visible = IsWindowVisible(window), Enabled = IsWindowEnabled(window), Rectangle = Rectangle(window)
        }).ToArray();
    }

    public static int[] Rectangle(IntPtr window)
    {
        return GetWindowRect(window, out RECT rect) ? new[] { rect.Left, rect.Top, rect.Right, rect.Bottom } :
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static int[] ClientSize(IntPtr window)
    {
        return GetClientRect(window, out RECT rect) ? new[] { rect.Right, rect.Bottom } :
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static int[] ClientRectangle(IntPtr window)
    {
        var point = new POINT();
        if (!GetClientRect(window, out RECT rect) || !ClientToScreen(window, ref point))
            throw new Win32Exception(Marshal.GetLastWin32Error());
        return new[] { point.X, point.Y, point.X + rect.Right, point.Y + rect.Bottom };
    }

    public static IntPtr Focus(IntPtr root)
    {
        uint thread = GetWindowThreadProcessId(root, out _);
        var info = new GUITHREADINFO { Size = (uint)Marshal.SizeOf<GUITHREADINFO>() };
        return GetGUIThreadInfo(thread, ref info) ? info.Focus : IntPtr.Zero;
    }

    public static IntPtr CaptureOwner(IntPtr root)
    {
        uint thread = GetWindowThreadProcessId(root, out _);
        var info = new GUITHREADINFO { Size = (uint)Marshal.SizeOf<GUITHREADINFO>() };
        return GetGUIThreadInfo(thread, ref info) ? info.Capture : IntPtr.Zero;
    }

    public static void Position(IntPtr window, int x, int y, int width, int height)
    {
        if (!SetWindowPos(window, IntPtr.Zero, x, y, width, height, 0x0004))
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static void Resize(IntPtr window, int width, int height)
    {
        if (!SetWindowPos(window, IntPtr.Zero, 0, 0, width, height, 0x0006))
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static void KeepVisible(IntPtr window)
    {
        // Keep the owned test window above unrelated apps while reading actual desktop pixels.
        if (!SetWindowPos(window, (IntPtr)(-1), 0, 0, 0, 0, 0x0013))
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static void Activate(IntPtr window, bool clickCaption = false)
    {
        if (GetForegroundWindow() == window || !IsWindowEnabled(window)) return;

        // Join the current foreground input queue only for the activation request.
        uint current = GetCurrentThreadId();
        uint foreground = GetWindowThreadProcessId(GetForegroundWindow(), out _);
        bool attached = foreground != 0 && foreground != current && AttachThreadInput(current, foreground, true);
        try { SetForegroundWindow(window); }
        finally { if (attached) AttachThreadInput(current, foreground, false); }

        // A scheduled runner can lack foreground permission. Click an exposed caption before the scenario starts.
        if (!clickCaption) return;
        Message(window, 0);
        if (GetForegroundWindow() == window) return;
        int[] bounds = Rectangle(window);
        var point = new POINT { X = bounds[0] + 48, Y = (bounds[1] + ClientRectangle(window)[1]) / 2 };
        long coordinates = (point.Y << 16) | (point.X & 0xffff);
        if (WindowFromPoint(point) == window && Message(window, 0x0084, 0, coordinates).ToInt32() == 2)
            Click(window, point, false);
    }

    private static readonly Dictionary<string, ushort> NamedKeys =
        new Dictionary<string, ushort>(StringComparer.OrdinalIgnoreCase)
    {
        { "BACKSPACE", 0x08 }, { "BS", 0x08 }, { "TAB", 0x09 }, { "ENTER", 0x0D }, { "ESC", 0x1B },
        { "END", 0x23 }, { "HOME", 0x24 }, { "LEFT", 0x25 }, { "UP", 0x26 }, { "RIGHT", 0x27 },
        { "DOWN", 0x28 }, { "DELETE", 0x2E }, { "DEL", 0x2E }, { "SPACE", 0x20 }, { "SUBTRACT", 0x6D },
        { "F1", 0x70 }, { "F2", 0x71 }, { "F3", 0x72 }, { "F4", 0x73 }, { "F5", 0x74 }, { "F6", 0x75 },
        { "F7", 0x76 }, { "F8", 0x77 }, { "F9", 0x78 }, { "F10", 0x79 }, { "F11", 0x7A }, { "F12", 0x7B },
    };

    private static INPUT KeyInput(ushort key, char text, bool up)
    {
        // KEYEVENTF_UNICODE (4) sends the character itself, KEYEVENTF_KEYUP (2) releases the key, and
        // KEYEVENTF_EXTENDEDKEY (1) marks the navigation keys the way SendKeys does
        bool extended = key >= 0x21 && key <= 0x28 || key == 0x2D || key == 0x2E;
        uint flags = (key == 0 ? 4u : 0u) | (up ? 2u : 0u) | (extended ? 1u : 0u);
        return new INPUT { Type = 1, Data = new INPUTDATA { Keyboard = new KEYBDINPUT {
            Key = key, Scan = key == 0 ? text : (ushort)0, Flags = flags } } };
    }

    // Type the SendKeys subset the scenarios use through SendInput. Printable characters go in as
    // Unicode characters, so the active keyboard layout cannot turn them into other keys or chords
    // (on a German layout '[' is AltGr+8); {NAMED} keys and ^ + % chords use virtual keys, which do
    // not depend on the layout either. Anything outside that subset fails instead of typing wrongly.
    // Like SendKeys, every event is injected on its own with a 1 ms pause after it.
    public static void TypeKeys(string keys)
    {
        var inputs = new List<INPUT>();
        var modifiers = new List<ushort>();
        for (int i = 0; i < keys.Length; i++)
        {
            char c = keys[i];
            if (c == '^') { modifiers.Add(0x11); continue; }
            if (c == '+') { modifiers.Add(0x10); continue; }
            if (c == '%') { modifiers.Add(0x12); continue; }
            if (c == '(' || c == ')') throw new ArgumentException("Unsupported key group in: " + keys);

            ushort key = 0;
            char text = c;
            if (c == '~') key = 0x0D;
            else if (c == '{')
            {
                int end = i + 2 <= keys.Length ? keys.IndexOf('}', i + 2) : -1;
                if (end < 0) throw new ArgumentException("Unclosed key name in: " + keys);
                string name = keys.Substring(i + 1, end - i - 1);
                i = end;
                if (name.Length == 1) text = name[0];
                else if (!NamedKeys.TryGetValue(name, out key))
                    throw new ArgumentException("Unsupported key {" + name + "} in: " + keys);
            }

            if (key == 0 && modifiers.Count > 0)
            {
                // A chord needs the key itself, and only letters and digits have layout-free key codes
                char upper = char.ToUpperInvariant(text);
                if (!(upper >= 'A' && upper <= 'Z' || upper >= '0' && upper <= '9'))
                    throw new ArgumentException("Unsupported chord key '" + text + "' in: " + keys);
                key = upper;
            }

            foreach (ushort modifier in modifiers) inputs.Add(KeyInput(modifier, '\0', false));
            inputs.Add(KeyInput(key, text, false));
            inputs.Add(KeyInput(key, text, true));
            for (int m = modifiers.Count - 1; m >= 0; m--) inputs.Add(KeyInput(modifiers[m], '\0', true));
            modifiers.Clear();
        }
        if (modifiers.Count > 0) throw new ArgumentException("Modifier without a key in: " + keys);

        foreach (INPUT input in inputs)
        {
            if (SendInput(1, new[] { input }, Marshal.SizeOf(typeof(INPUT))) != 1)
                throw new Win32Exception(Marshal.GetLastWin32Error());
            System.Threading.Thread.Sleep(1);
        }
    }

    public static void DragPoints(IntPtr window, int[][] points, ushort modifier = 0, Action<int> afterPoint = null)
    {
        if (points == null || points.Length == 0)
            throw new ArgumentException("At least one point is required.", nameof(points));
        if (GetForegroundWindow() != GetAncestor(window, 2))
            throw new InvalidOperationException("The target does not own foreground input.");

        MoveCursor(points[0][0], points[0][1]);
        if (WindowFromPoint(new POINT { X = points[0][0], Y = points[0][1] }) != window)
            throw new InvalidOperationException("The target does not own the drag start point.");

        int size = Marshal.SizeOf(typeof(INPUT));
        var mouseDown = new INPUT { Data = new INPUTDATA { Mouse = new MOUSEINPUT { Flags = 2 } } };
        var mouseUp = new INPUT { Data = new INPUTDATA { Mouse = new MOUSEINPUT { Flags = 4 } } };
        bool modifierHeld = false;
        bool buttonHeld = false;
        try
        {
            if (modifier != 0)
            {
                if (SendInput(1, new[] { KeyInput(modifier, '\0', false) }, size) != 1)
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                modifierHeld = true;
            }
            if (SendInput(1, new[] { mouseDown }, size) != 1)
                throw new Win32Exception(Marshal.GetLastWin32Error());
            buttonHeld = true;
            System.Threading.Thread.Sleep(20);
            afterPoint?.Invoke(0);
            for (int i = 1; i < points.Length; ++i)
            {
                MoveCursor(points[i][0], points[i][1]);
                System.Threading.Thread.Sleep(25);
                afterPoint?.Invoke(i);
            }
        }
        finally
        {
            if (buttonHeld) SendInput(1, new[] { mouseUp }, size);
            if (modifierHeld) SendInput(1, new[] { KeyInput(modifier, '\0', true) }, size);
        }
    }

    public static void CtrlClickCenter(IntPtr window)
    {
        var bounds = ClientRectangle(window);
        var point = new POINT { X = (bounds[0] + bounds[2]) / 2, Y = (bounds[1] + bounds[3]) / 2 };
        if (GetForegroundWindow() != GetAncestor(window, 2))
            throw new InvalidOperationException("The target does not own foreground input.");
        Click(window, point, true);
    }

    public static void ClickPoint(IntPtr window, int x, int y, bool control = false)
    {
        Click(window, new POINT { X = x, Y = y }, control);
    }

    private static void Click(IntPtr window, POINT point, bool control)
    {
        // Verify the recipient before injecting the click and its optional modifier in input-queue order.
        MoveCursor(point.X, point.Y);
        if (WindowFromPoint(point) != window)
            throw new InvalidOperationException("The target does not own the click point.");
        var mouseDown = new INPUT { Data = new INPUTDATA { Mouse = new MOUSEINPUT { Flags = 2 } } };
        var mouseUp = new INPUT { Data = new INPUTDATA { Mouse = new MOUSEINPUT { Flags = 4 } } };
        var releaseControl = KeyInput(0x11, '\0', true);
        var inputs = control ? new[] { KeyInput(0x11, '\0', false), mouseDown, mouseUp, releaseControl } :
            new[] { mouseDown, mouseUp };
        int size = Marshal.SizeOf(typeof(INPUT));
        if (SendInput((uint)inputs.Length, inputs, size) != inputs.Length)
        {
            int error = Marshal.GetLastWin32Error();
            var release = control ? new[] { mouseUp, releaseControl } : new[] { mouseUp };
            SendInput((uint)release.Length, release, size);
            throw new Win32Exception(error);
        }
    }

    public static void Expose(IntPtr window)
    {
        IntPtr root = GetAncestor(window, 2);

        // Keep selection colors consistent and check for overlays covering only part of the control.
        for (int attempt = 0; ; ++attempt)
        {
            int[] rect = ClientRectangle(window);
            int left = rect[0], top = rect[1], right = rect[2] - 1, bottom = rect[3] - 1;
            var points = new POINT[]
            {
                new() { X = (left + right) / 2, Y = (top + bottom) / 2 },
                new() { X = left, Y = top }, new() { X = right, Y = top },
                new() { X = left, Y = bottom }, new() { X = right, Y = bottom }
            };
            string problem = null;
            foreach (var point in points)
            {
                IntPtr hit = WindowFromPoint(point);
                if (hit == root || IsChild(root, hit)) continue;
                problem = hit == IntPtr.Zero ? "The test window is off screen." :
                    $"{Class(hit)} is covering {Class(window)}.";
                break;
            }
            if (problem == null && GetForegroundWindow() == root) return;
            if (attempt == 10) throw new InvalidOperationException(problem ?? "The test window lost focus.");
            if (attempt == 0 || attempt == 5)
            {
                Activate(root);
                Message(root, 0);
                KeepVisible(root);
            }
            System.Threading.Thread.Sleep(50);
        }
    }

    public static void Repaint(IntPtr window, bool partial = false)
    {
        bool success;
        if (partial)
        {
            int[] size = ClientSize(window);
            var rect = new RECT { Left = size[0] / 4, Top = size[1] / 4,
                Right = size[0] * 3 / 4, Bottom = size[1] * 3 / 4 };
            success = RedrawRect(window, ref rect, IntPtr.Zero, 0x0105);
        }
        else success = RedrawWindow(window, IntPtr.Zero, IntPtr.Zero, 0x0185);
        if (!success) throw new Win32Exception(Marshal.GetLastWin32Error());
    }

    public static IntPtr Cover(IntPtr window)
    {
        int[] rect = Rectangle(window);
        IntPtr cover = CreateWindowEx(0x08000088, "Static", "WinDirStat repaint test", 0x90000000,
            rect[0], rect[1], rect[2] - rect[0], rect[3] - rect[1], IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        if (cover == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
        UpdateWindow(cover);
        DwmFlush();
        return cover;
    }

    public static TestFrame Capture(IntPtr window, bool allowOcclusion = false)
    {
        // Read displayed pixels without sending WM_PRINT or forcing the target to repaint.
        IntPtr previousDpi = SetThreadDpiAwarenessContext((IntPtr)(-4));
        IntPtr screen = IntPtr.Zero, memory = IntPtr.Zero, bitmap = IntPtr.Zero, previous = IntPtr.Zero;
        try
        {
            if (!IsWindowVisible(window)) throw new InvalidOperationException("Cannot capture a hidden window.");
            if (!allowOcclusion) Expose(window);
            GetClientRect(window, out RECT rect);
            var point = new POINT();
            ClientToScreen(window, ref point);
            int left = GetSystemMetrics(76), top = GetSystemMetrics(77);
            if (rect.Right < 1 || rect.Bottom < 1 || point.X < left || point.Y < top ||
                point.X + rect.Right > left + GetSystemMetrics(78) ||
                point.Y + rect.Bottom > top + GetSystemMetrics(79))
                throw new InvalidOperationException("Capture target must fit entirely on the desktop.");
            DwmFlush();
            screen = GetDC(IntPtr.Zero);
            memory = CreateCompatibleDC(screen);
            bitmap = CreateCompatibleBitmap(screen, rect.Right, rect.Bottom);
            if (screen == IntPtr.Zero || memory == IntPtr.Zero || bitmap == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error());
            previous = SelectObject(memory, bitmap);
            if (!BitBlt(memory, 0, 0, rect.Right, rect.Bottom, screen, point.X, point.Y, 0x40CC0020))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            SelectObject(memory, previous);
            previous = IntPtr.Zero;
            var info = new BITMAPINFO { Size = 40, Width = rect.Right, Height = -rect.Bottom, Planes = 1, BitCount = 32 };
            var pixels = new byte[checked(rect.Right * rect.Bottom * 4)];
            if (GetDIBits(screen, bitmap, 0, (uint)rect.Bottom, pixels, ref info, 0) != rect.Bottom)
                throw new Win32Exception(Marshal.GetLastWin32Error());
            return new TestFrame { Width = rect.Right, Height = rect.Bottom, Pixels = pixels };
        }
        finally
        {
            // Release every GDI object even when capture fails halfway through.
            if (previous != IntPtr.Zero) SelectObject(memory, previous);
            if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
            if (memory != IntPtr.Zero) DeleteDC(memory);
            if (screen != IntPtr.Zero) ReleaseDC(IntPtr.Zero, screen);
            if (previousDpi != IntPtr.Zero) SetThreadDpiAwarenessContext(previousDpi);
        }
    }

    public static double Difference(TestFrame expected, TestFrame actual, int tolerance = 8)
    {
        // Ignore alpha and small color-rounding changes; count changed pixels, not channels.
        if (expected.Width != actual.Width || expected.Height != actual.Height) return 1;
        int changed = 0;
        for (int offset = 0; offset < expected.Pixels.Length; offset += 4)
        {
            if (Math.Abs(expected.Pixels[offset] - actual.Pixels[offset]) > tolerance ||
                Math.Abs(expected.Pixels[offset + 1] - actual.Pixels[offset + 1]) > tolerance ||
                Math.Abs(expected.Pixels[offset + 2] - actual.Pixels[offset + 2]) > tolerance) ++changed;
        }
        return (double)changed / (expected.Width * expected.Height);
    }

    public static int ColorCount(TestFrame frame)
    {
        var colors = new HashSet<int>();
        for (int offset = 0; offset < frame.Pixels.Length; offset += 4)
            colors.Add(frame.Pixels[offset] | (frame.Pixels[offset + 1] << 8) | (frame.Pixels[offset + 2] << 16));
        return colors.Count;
    }
}
