using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using Microsoft.Win32;

namespace BatteryMonitor.Services
{
    // 由用户在设备页主动打开已安装的 Z HUB 或它随附的 ZG4 手册。
    internal static class Zg4Support
    {
        private static readonly string DirectoryPath = FindInstallation();
        private static readonly string Hub = Path.Combine(DirectoryPath, "z_hub.exe");
        private static readonly string Manual = Path.Combine(DirectoryPath, "data", "flutter_assets", "assets",
            "zhulinniao", "zhulinniao_zg4_sdrive_manual.pdf");

        public static bool HasHub => File.Exists(Hub);
        public static bool HasManual => File.Exists(Manual);
        public static bool OpenHub() => Open(Hub);
        public static bool OpenManual() => Open(Manual);

        private static string FindInstallation()
        {
            const string key = @"HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{B2C3D4E5-F6A7-4B5C-9D8E-8F9A0B1C2D3G}}_is1";
            try
            {
                if (Registry.GetValue(key, "InstallLocation", null) is string installed &&
                    Path.IsPathFullyQualified(installed) && File.Exists(Path.Combine(installed, "z_hub.exe")))
                    return installed;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
                AppLog.Warn("ZG4", "无法读取 Z HUB 安装位置。");
            }
            return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Z HUB");
        }

        private static bool Open(string path)
        {
            if (!File.Exists(path)) return false;
            try
            {
                using var process = Process.Start(new ProcessStartInfo(path)
                {
                    WorkingDirectory = DirectoryPath,
                    UseShellExecute = true
                });
                return true;
            }
            catch (Exception ex) when (ex is Win32Exception or IOException or UnauthorizedAccessException or InvalidOperationException)
            {
                return false;
            }
        }
    }
}
