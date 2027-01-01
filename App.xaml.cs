using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.Win32;
using BatteryMonitor.Models;
using BatteryMonitor.Services;
using BatteryMonitor.Views;

namespace BatteryMonitor
{
    public partial class App : Application
    {
        private static Mutex? s_singleInstanceMutex;
        private static DispatcherQueue? s_dispatcherQueue;

        private static FlyoutWindow? s_flyoutWindow;
        private static SettingsWindow? s_settingsWindow;
        private static readonly Dictionary<string, Zg4SettingsWindow> Zg4Windows = new(StringComparer.OrdinalIgnoreCase);
        // The native device list merges the F2 cable and dongle into a single card.
        private static F2SettingsWindow? s_f2Window;

        // GC roots for unmanaged callbacks
        private static NativeCore.CoreStateChangeCallback? s_onStateChange;
        private static NativeCore.CoreBarClickCallback? s_onBarClick;
        private static NativeCore.CoreTrayRightClickCallback? s_onTrayRightClick;

        public App()
        {
            // 全量日志必须在任何业务逻辑之前初始化，保证启动崩溃也能留下记录
            AppLog.Init("App 构造函数");
            AppLog.InstallGlobalHandlers();
            AppLog.Info("APP", "BatteryMonitor 托管层启动");

            this.UnhandledException += (s, e) =>
            {
                AppLog.Fatal("XAML", "XAML 线程未处理异常: " + e.Message, e.Exception);
                // 不设置 Handled，保留原始崩溃行为，便于 WER 记录
            };

            try
            {
                this.InitializeComponent();
                AppLog.Debug("APP", "InitializeComponent 完成");
            }
            catch (Exception ex)
            {
                AppLog.Fatal("APP", "InitializeComponent 失败", ex);
                throw;
            }
        }

        protected override void OnLaunched(LaunchActivatedEventArgs args)
        {
            AppLog.Info("APP", "OnLaunched 进入");
            try
            {
                // Ensure working directory is application base directory (prevents System32 on auto-start)
                Directory.SetCurrentDirectory(AppContext.BaseDirectory);
                AppLog.Info("APP", "当前工作目录设置为: " + Directory.GetCurrentDirectory());

                const string mutexName = @"Local\BatteryMonitorSingleInstance";
                s_singleInstanceMutex = new Mutex(true, mutexName, out bool createdNew);
                AppLog.Info("APP", "单实例互斥量创建完成 createdNew=" + createdNew +
                    " 进程=" + Environment.ProcessId + " 映像=" + (Environment.ProcessPath ?? "unknown"));
                if (!createdNew)
                {
                    AppLog.Warn("APP", "已有实例在运行，本次启动主动退出（Environment.Exit(0)）");
                    Environment.Exit(0);
                    return;
                }

                // Clean legacy startup entries and synchronize to new executable
                MigrateAndCleanAutoStartRegistry();

                s_dispatcherQueue = DispatcherQueue.GetForCurrentThread();
                AppLog.Info("APP", "DispatcherQueue 获取结果: " + (s_dispatcherQueue != null ? "成功" : "为空"));

                // Initialize Windows 11 Acrylic Flyout Window
                AppLog.Debug("APP", "开始创建 FlyoutWindow");
                s_flyoutWindow = new FlyoutWindow();
                AppLog.Info("APP", "FlyoutWindow 创建完成");

                // Setup callbacks
                s_onStateChange = OnDeviceStateChanged;
                s_onBarClick = OnTaskbarBarClicked;
                s_onTrayRightClick = OnTrayRightClicked;

                NativeCore.RapooCore_SetCallbacks(s_onStateChange, s_onBarClick, s_onTrayRightClick);
                AppLog.Info("APP", "原生回调已注册 (状态变更/任务栏点击/托盘右键)");

                // Initialize native hardware telemetry and taskbar bar
                AppLog.Debug("APP", "调用 RapooCore_Init 初始化原生层");
                NativeCore.RapooCore_Init();
                AppLog.Info("APP", "RapooCore_Init 返回，启动流程完成");
            }
            catch (Exception ex)
            {
                AppLog.Fatal("APP", "OnLaunched 启动流程异常，应用将退出", ex);
                throw;
            }
        }

        private static void OnDeviceStateChanged()
        {
            AppLog.Trace("APP", "收到原生状态变更回调，排队刷新 UI");
            s_dispatcherQueue?.TryEnqueue(() =>
            {
                AppLog.Trace("APP", "UI 线程执行 FlyoutWindow.RefreshState");
                s_flyoutWindow?.RefreshState();
                if (Zg4Windows.Count > 0 || s_f2Window != null)
                {
                    var devices = NativeCore.GetAllDevices();
                    foreach (var (id, window) in Zg4Windows)
                    {
                        window.UpdateDevice(devices.Find(d => string.Equals(d.Id, id, StringComparison.OrdinalIgnoreCase)));
                    }
                    s_f2Window?.UpdateDevice(devices.Find(d => NativeCore.RapooCore_IsF2TurboPlus(d.Id)));
                }
            });
        }

        private static void OnTaskbarBarClicked()
        {
            AppLog.Debug("APP", "收到任务栏点击回调，排队切换飞出窗口");
            s_dispatcherQueue?.TryEnqueue(() =>
            {
                AppLog.Debug("APP", "UI 线程执行 FlyoutWindow.Toggle");
                s_flyoutWindow?.Toggle();
            });
        }

        private static void OnTrayRightClicked(int x, int y)
        {
            AppLog.Debug("APP", "收到托盘右键回调 x=" + x + " y=" + y);
            s_dispatcherQueue?.TryEnqueue(() =>
            {
                ShowSettingsWindow();
            });
        }

        internal static void ShowZg4Settings(DeviceModel device)
        {
            if (!Zg4Windows.TryGetValue(device.Id, out var window))
            {
                window = new Zg4SettingsWindow(device);
                Zg4Windows.Add(device.Id, window);
                window.Closed += (_, _) => Zg4Windows.Remove(device.Id);
            }
            else if (window.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } presenter)
            {
                presenter.Restore();
            }
            window.Activate();
        }

        internal static void ShowF2Settings(DeviceModel device)
        {
            if (s_f2Window == null)
            {
                s_f2Window = new F2SettingsWindow(device);
                s_f2Window.Closed += (_, _) => s_f2Window = null;
            }
            else
            {
                s_f2Window.UpdateDevice(device);
                if (s_f2Window.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } presenter)
                    presenter.Restore();
            }
            s_f2Window.Activate();
        }

        public static void ShowSettingsWindow()
        {
            s_dispatcherQueue?.TryEnqueue(() =>
            {
                if (s_settingsWindow == null)
                {
                    s_settingsWindow = new SettingsWindow();
                    s_settingsWindow.Closed += (s, e) => { s_settingsWindow = null; };
                }
                s_settingsWindow.Activate();
            });
        }

        private static void MigrateAndCleanAutoStartRegistry()
        {
            const string runRegKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
            const string appRunName = "BatteryMonitor";
            string[] legacyNames = new[] { "RapooTray", "rapoo-tray" };

            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(runRegKey, true);
                if (key == null)
                {
                    AppLog.Warn("REG", "无法打开自启动注册表键(HKCU\\" + runRegKey + ")，跳过迁移");
                    return;
                }

                bool hadLegacyAutoStart = false;
                foreach (var legacy in legacyNames)
                {
                    object? legacyValue = key.GetValue(legacy);
                    if (legacyValue != null)
                    {
                        hadLegacyAutoStart = true;
                        AppLog.Info("REG", "删除旧自启动项 " + legacy + " 原值=" + legacyValue);
                        key.DeleteValue(legacy, false);
                    }
                }

                string currentExePath = Environment.ProcessPath ?? "";
                if (!string.IsNullOrEmpty(currentExePath))
                {
                    if (hadLegacyAutoStart || key.GetValue(appRunName) != null)
                    {
                        AppLog.Info("REG", "写入自启动项 " + appRunName + " = \"" + currentExePath + "\"");
                        key.SetValue(appRunName, $"\"{currentExePath}\"");
                    }
                    else
                    {
                        AppLog.Debug("REG", "未开启自启动，注册表无需同步");
                    }
                }
                else
                {
                    AppLog.Warn("REG", "Environment.ProcessPath 为空，跳过自启动项同步");
                }
            }
            catch (Exception ex)
            {
                AppLog.Error("REG", "迁移自启动注册表项失败", ex);
            }
        }

        public static void ExitApplication()
        {
            AppLog.Info("APP", "ExitApplication 调用，开始清理原生层");
            try
            {
                NativeCore.RapooCore_Cleanup();
                AppLog.Info("APP", "RapooCore_Cleanup 返回");
            }
            catch (Exception ex)
            {
                AppLog.Error("APP", "RapooCore_Cleanup 异常", ex);
            }

            try
            {
                s_singleInstanceMutex?.ReleaseMutex();
            }
            catch (Exception ex)
            {
                AppLog.Warn("APP", "释放单实例互斥量失败: " + ex.Message);
            }
            s_singleInstanceMutex?.Dispose();
            AppLog.Info("APP", "即将调用 Environment.Exit(0) 结束进程");
            AppLog.Shutdown("ExitApplication");
            Environment.Exit(0);
        }
    }
}
