using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using BatteryMonitor.Models;

namespace BatteryMonitor.Services
{
    public static class NativeCore
    {
        private const string DllName = "rapoo_core.dll";

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        public delegate void CoreStateChangeCallback();

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        public delegate void CoreBarClickCallback();

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        public delegate void CoreTrayRightClickCallback(int x, int y);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_Init();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_Cleanup();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetCallbacks(
            CoreStateChangeCallback onStateChange,
            CoreBarClickCallback onBarClick,
            CoreTrayRightClickCallback onTrayRightClick
        );

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetDeviceCount();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_GetDevice(int index, out DeviceStateExport outState);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        private static extern bool RapooCore_GetDeviceWithSleepSeconds(int index, out DeviceStateExport outState, out int sleepSeconds);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_GetPrimaryDevice(out DeviceStateExport outState);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_Refresh();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode, ExactSpelling = true)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_IsZg4(string deviceId);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode, ExactSpelling = true)]
        internal static extern int RapooCore_Zg4Exchange(string deviceId, int operation, int command,
            [In] byte[] parameters, int count, [Out] byte[] response, int capacity);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode, ExactSpelling = true)]
        [return: MarshalAs(UnmanagedType.I1)]
        internal static extern bool RapooCore_IsF2TurboPlus(string deviceId);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode, ExactSpelling = true)]
        internal static extern int RapooCore_F2Exchange(string deviceId, int command, int address,
            [In, Out, MarshalAs(UnmanagedType.LPArray, SizeConst = 10)] byte[] data, int count);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern void RapooCore_SetPinned(string deviceId);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern void RapooCore_SetCustomName(string deviceId, string customName);

        [StructLayout(LayoutKind.Sequential)]
        public struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_GetBarRect(out RECT outRect);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_UpdateBar();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarEnabled([MarshalAs(UnmanagedType.I1)] bool enabled);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_IsBarEnabled();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarPosition(int pos);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarPosition();



        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarDeviceCount(int count);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarDeviceCount();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarOffsetY(int offset);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarOffsetY();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarSpacing(int spacing);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarSpacing();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarShowIcon([MarshalAs(UnmanagedType.I1)] bool show);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_IsBarShowIcon();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarShowPercent([MarshalAs(UnmanagedType.I1)] bool show);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool RapooCore_IsBarShowPercent();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarIconSize(int size);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarIconSize();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarIconOffsetY(int offset);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarIconOffsetY();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarFontSize(int size);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarFontSize();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarIconColorMode(int mode);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarIconColorMode();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void RapooCore_SetBarColorMode(int mode);

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int RapooCore_GetBarColorMode();

        [DllImport(DllName, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern void RapooCore_UpdateTrayTooltip(string tip);

        public static List<DeviceModel> GetAllDevices()
        {
            var list = new List<DeviceModel>();
            int count = RapooCore_GetDeviceCount();
            for (int i = 0; i < count; i++)
            {
                if (RapooCore_GetDeviceWithSleepSeconds(i, out var exp, out int sleepSeconds))
                {
                    var device = DeviceModel.FromExport(exp);
                    device.SleepSeconds = sleepSeconds;
                    list.Add(device);
                }
            }
            return list;
        }
    }
}
