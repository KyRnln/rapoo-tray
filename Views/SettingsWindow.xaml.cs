using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using Microsoft.UI.Composition.SystemBackdrops;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;
using BatteryMonitor.Models;
using BatteryMonitor.Services;
using Windows.Graphics;

namespace BatteryMonitor.Views
{
    public sealed partial class SettingsWindow : Window
    {
        private AppWindow _appWindow;
        private const string RunRegKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string AppRunName = "BatteryMonitor";

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetCursorPos(out POINT lpPoint);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT
        {
            public int X;
            public int Y;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
        private struct MONITORINFO
        {
            public int cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO lpmi);

        private static Brush GetBrush(string key, Windows.UI.Color fallback)
        {
            try
            {
                if (Application.Current.Resources.TryGetValue(key, out var val) && val is Brush b)
                    return b;
                string theme = Application.Current.RequestedTheme == ApplicationTheme.Dark ? "Dark" : "Light";
                if (Application.Current.Resources.ThemeDictionaries.TryGetValue(theme, out var dictObj) && dictObj is ResourceDictionary rd)
                {
                    if (rd.TryGetValue(key, out var val2) && val2 is Brush b2)
                        return b2;
                }
            }
            catch { }
            return new SolidColorBrush(fallback);
        }

        public SettingsWindow()
        {
            this.InitializeComponent();

            this.SystemBackdrop = new MicaBackdrop() { Kind = MicaKind.Base };

            var hWnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
            var windowId = Microsoft.UI.Win32Interop.GetWindowIdFromWindow(hWnd);
            _appWindow = AppWindow.GetFromWindowId(windowId);

            // Title bar icon: unpackaged WinUI windows do not always pick up the exe icon.
            try
            {
                var iconPath = System.IO.Path.Combine(AppContext.BaseDirectory, "res", "app.ico");
                if (System.IO.File.Exists(iconPath)) _appWindow.SetIcon(iconPath);
            }
            catch
            {
            }

            uint dpi = GetDpiForWindow(hWnd);
            if (dpi == 0) dpi = 96;
            double scale = dpi / 96.0;

            int winW = (int)Math.Round(960 * scale);
            int winH = (int)Math.Round(680 * scale);

            GetCursorPos(out var pt);
            IntPtr hMon = MonitorFromPoint(pt, 2 /* MONITOR_DEFAULTTONEAREST */);
            MONITORINFO mi = new MONITORINFO();
            mi.cbSize = Marshal.SizeOf<MONITORINFO>();
            GetMonitorInfo(hMon, ref mi);

            int posX = mi.rcWork.Left + (mi.rcWork.Right - mi.rcWork.Left - winW) / 2;
            int posY = mi.rcWork.Top + (mi.rcWork.Bottom - mi.rcWork.Top - winH) / 2;

            _appWindow.MoveAndResize(new RectInt32(posX, posY, winW, winH));
            this.Title = "Battery Monitor 设置";

            NavView.SelectedItem = NavView.MenuItems[0];
            LoadPersonalizationPage();
        }

        private void OnNavSelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
        {
            if (args.SelectedItem is NavigationViewItem item)
            {
                string tag = item.Tag?.ToString() ?? "";
                switch (tag)
                {
                    case "Personalization":
                        LoadPersonalizationPage();
                        break;
                    case "Devices":
                        LoadDevicesPage();
                        break;
                    case "General":
                        LoadGeneralPage();
                        break;
                    case "About":
                        LoadAboutPage();
                        break;
                }
            }
        }

        private void LoadPersonalizationPage()
        {
            ContentArea.Children.Clear();

            AddHeader("个性化设置");

            var toggleBar = CreateRightToggleSwitch(NativeCore.RapooCore_IsBarEnabled());
            toggleBar.Toggled += (s, e) =>
            {
                NativeCore.RapooCore_SetBarEnabled(toggleBar.IsOn);
                SaveRegDword("ShowTaskbarBar", toggleBar.IsOn ? 1 : 0);
            };
            ContentArea.Children.Add(CreateSettingCard("在任务栏显示设备电量", toggleBar));

            var displayMode = new ComboBox { Width = 240 };
            displayMode.Items.Add("图标 + 百分比（默认）");
            displayMode.Items.Add("仅百分比");
            displayMode.Items.Add("仅图标");
            displayMode.SelectedIndex = !NativeCore.RapooCore_IsBarShowIcon() ? 1 :
                NativeCore.RapooCore_IsBarShowPercent() ? 0 : 2;
            ToolTipService.SetToolTip(displayMode, "宽度自动适配。悬停查看设备名称和电量，点击打开设备列表。");
            ContentArea.Children.Add(CreateSettingCard("显示内容", displayMode));

            // 2. 停靠位置
            var posCombo = new ComboBox
            {
                Width = 240,
            };
            posCombo.Items.Add("靠左侧 (小组件)");
            posCombo.Items.Add("居中空白区域");
            posCombo.Items.Add("靠右侧 (系统托盘)");
            posCombo.SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarPosition(), 0, 2);
            posCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarPosition(posCombo.SelectedIndex);
                SaveRegDword("TaskbarBarPosition", posCombo.SelectedIndex);
            };
            ContentArea.Children.Add(CreateSettingCard("任务栏停靠位置", posCombo));

            // 3. 同时显示的设备数量（1~5）
            int curDeviceCount = Math.Clamp(NativeCore.RapooCore_GetBarDeviceCount(), 1, 5);
            var deviceCountBox = new NumberBox
            {
                Minimum = 1,
                Maximum = 5,
                SmallChange = 1,
                LargeChange = 1,
                Value = curDeviceCount,
                Width = 140,
                SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact
            };
            bool updatingDeviceCount = false;
            deviceCountBox.ValueChanged += (s, e) =>
            {
                if (updatingDeviceCount || double.IsNaN(e.NewValue)) return;
                int count = Math.Clamp((int)Math.Round(e.NewValue), 1, 5);
                if (!e.NewValue.Equals((double)count))
                {
                    updatingDeviceCount = true;
                    deviceCountBox.Value = count;
                    updatingDeviceCount = false;
                }
                NativeCore.RapooCore_SetBarDeviceCount(count);
                SaveRegDword("TaskbarBarDeviceCount", count);
            };
            var deviceCountHint = new TextBlock
            {
                Text = "按设备管理中的排序显示，最多 5 个；实际设备不足时只显示现有设备",
                FontSize = 11,
                Foreground = GetBrush("TextFillColorSecondaryBrush", Windows.UI.Color.FromArgb(180, 128, 128, 128)),
                TextWrapping = TextWrapping.Wrap,
                TextAlignment = TextAlignment.Right,
                MaxWidth = 360,
                HorizontalAlignment = HorizontalAlignment.Right
            };
            var deviceCountPanel = new StackPanel
            {
                Orientation = Orientation.Vertical,
                Spacing = 4,
                HorizontalAlignment = HorizontalAlignment.Right
            };
            deviceCountPanel.Children.Add(deviceCountBox);
            deviceCountPanel.Children.Add(deviceCountHint);
            ContentArea.Children.Add(CreateSettingCard("同时显示的设备数量", deviceCountPanel));


            int curIconSize = NativeCore.RapooCore_GetBarIconSize();
            var iconSizeSlider = new Slider
            {
                Minimum = 12,
                Maximum = 28,
                StepFrequency = 1,
                Value = curIconSize > 0 ? curIconSize : 16,
                Width = 200
            };
            var iconSizeText = new TextBlock
            {
                Text = $"{iconSizeSlider.Value} px",
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 10, 0)
            };

            var iconSizePanel = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                VerticalAlignment = VerticalAlignment.Center
            };
            iconSizePanel.Children.Add(iconSizeText);
            iconSizePanel.Children.Add(iconSizeSlider);

            iconSizeSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                iconSizeText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarIconSize(val);
                SaveRegDword("TaskbarBarIconSize", val);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标大小", iconSizePanel));

            // 7. 设备图标上下偏移
            int curOffsetY = NativeCore.RapooCore_GetBarIconOffsetY();
            var offsetSlider = new Slider
            {
                Minimum = -8,
                Maximum = 8,
                StepFrequency = 1,
                Value = curOffsetY,
                Width = 200
            };
            var offsetText = new TextBlock { Text = $"{offsetSlider.Value} px", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) };
            var offsetPanel = new StackPanel { Orientation = Orientation.Horizontal };
            offsetPanel.Children.Add(offsetText);
            offsetPanel.Children.Add(offsetSlider);

            offsetSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                offsetText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarIconOffsetY(val);
                SaveRegDword("TaskbarBarIconOffsetY", val);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标上下偏移", offsetPanel));

            // 8. 字体文本大小
            int curFontSize = NativeCore.RapooCore_GetBarFontSize();
            var fontSizeSlider = new Slider
            {
                Minimum = 9,
                Maximum = 16,
                StepFrequency = 1,
                Value = curFontSize > 0 ? curFontSize : 15,
                Width = 200
            };
            var fontSizeText = new TextBlock { Text = $"{fontSizeSlider.Value} pt", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) };
            var fontSizePanel = new StackPanel { Orientation = Orientation.Horizontal };
            fontSizePanel.Children.Add(fontSizeText);
            fontSizePanel.Children.Add(fontSizeSlider);

            fontSizeSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                fontSizeText.Text = $"{val} pt";
                NativeCore.RapooCore_SetBarFontSize(val);
                SaveRegDword("TaskbarBarFontSize", val);
            };
            ContentArea.Children.Add(CreateSettingCard("电量数字大小", fontSizePanel));

            int curSpacing = NativeCore.RapooCore_GetBarSpacing();
            var spacingSlider = new Slider
            {
                Minimum = 0,
                Maximum = 8,
                StepFrequency = 1,
                Value = curSpacing >= 0 ? curSpacing : 2,
                Width = 200
            };
            var spacingText = new TextBlock { Text = $"{spacingSlider.Value} px", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) };
            var spacingPanel = new StackPanel { Orientation = Orientation.Horizontal };
            spacingPanel.Children.Add(spacingText);
            spacingPanel.Children.Add(spacingSlider);

            spacingSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                spacingText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarSpacing(val);
            };
            ContentArea.Children.Add(CreateSettingCard("图标、数字与闪电间距", spacingPanel));

            // 10. 设备图标颜色
            var iconColorCombo = new ComboBox
            {
                Width = 240,
            };
            iconColorCombo.Items.Add("跟随系统主题 (默认)");
            iconColorCombo.Items.Add("纯黑色");
            iconColorCombo.Items.Add("系统强调色");
            iconColorCombo.SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarIconColorMode(), 0, 2);
            iconColorCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarIconColorMode(iconColorCombo.SelectedIndex);
                SaveRegDword("TaskbarBarIconColor", iconColorCombo.SelectedIndex);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标颜色", iconColorCombo));

            var barColorCombo = new ComboBox
            {
                Width = 240,
            };
            barColorCombo.Items.Add("跟随系统主题 (默认)");
            barColorCombo.Items.Add("纯黑色");
            barColorCombo.Items.Add("系统强调色");
            barColorCombo.SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarColorMode(), 0, 2);
            barColorCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarColorMode(barColorCombo.SelectedIndex);
                SaveRegDword("TaskbarBarColor", barColorCombo.SelectedIndex);
            };
            ToolTipService.SetToolTip(barColorCombo, "电量 ≤ 20% 显示橙色，≤ 10% 显示红色，充电时显示绿色闪电。");
            ContentArea.Children.Add(CreateSettingCard("电量数字颜色", barColorCombo));

            void UpdateDisplayControls()
            {
                iconSizeSlider.IsEnabled = offsetSlider.IsEnabled = iconColorCombo.IsEnabled = displayMode.SelectedIndex != 1;
                fontSizeSlider.IsEnabled = barColorCombo.IsEnabled = displayMode.SelectedIndex != 2;
            }
            UpdateDisplayControls();
            displayMode.SelectionChanged += (sender, args) =>
            {
                if (displayMode.SelectedIndex < 0) return;
                bool showIcon = displayMode.SelectedIndex != 1;
                bool showPercent = displayMode.SelectedIndex != 2;
                if (showIcon) NativeCore.RapooCore_SetBarShowIcon(true);
                NativeCore.RapooCore_SetBarShowPercent(showPercent);
                if (!showIcon) NativeCore.RapooCore_SetBarShowIcon(false);
                UpdateDisplayControls();
            };

            int curBarOffsetY = Math.Clamp(NativeCore.RapooCore_GetBarOffsetY(), -16, 16);
            var barOffsetSlider = new Slider
            {
                Minimum = -16,
                Maximum = 16,
                StepFrequency = 1,
                Value = curBarOffsetY,
                Width = 200
            };
            var barOffsetText = new TextBlock
            {
                Text = FormatBarOffset(curBarOffsetY),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 10, 0)
            };
            var barOffsetPanel = new StackPanel { Orientation = Orientation.Horizontal };
            barOffsetPanel.Children.Add(barOffsetText);
            barOffsetPanel.Children.Add(barOffsetSlider);
            barOffsetSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                barOffsetText.Text = FormatBarOffset(val);
                NativeCore.RapooCore_SetBarOffsetY(val);
                SaveRegDword("TaskbarBarOffsetY", val);
            };
            ContentArea.Children.Add(CreateSettingCard("整体上下偏移", barOffsetPanel));
        }

        private void LoadDevicesPage()
        {
            ContentArea.Children.Clear();

            AddHeader("设备管理");

            var devices = NativeCore.GetAllDevices();
            if (devices.Count == 0)
            {
                var emptyCard = new Border
                {
                    Background = GetBrush("CardBackgroundFillColorDefaultBrush", Windows.UI.Color.FromArgb(20, 128, 128, 128)),
                    CornerRadius = new CornerRadius(6),
                    Padding = new Thickness(24),
                    Child = new TextBlock
                    {
                        Text = "当前未检测到任何雷柏外设。请确认无线接收器已插入或设备已处于开机连接状态。",
                        HorizontalAlignment = HorizontalAlignment.Center,
                        Foreground = GetBrush("TextFillColorSecondaryBrush", Windows.UI.Color.FromArgb(180, 128, 128, 128))
                    }
                };
                ContentArea.Children.Add(emptyCard);
                return;
            }

            foreach (var dev in devices)
            {
                var card = new Border
                {
                    Background = GetBrush("CardBackgroundFillColorDefaultBrush", Windows.UI.Color.FromArgb(20, 128, 128, 128)),
                    BorderBrush = GetBrush("CardStrokeColorDefaultBrush", Windows.UI.Color.FromArgb(30, 128, 128, 128)),
                    BorderThickness = new Thickness(1),
                    CornerRadius = new CornerRadius(6),
                    Padding = new Thickness(16, 12, 16, 12)
                };

                var grid = new Grid();
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                var icon = new FontIcon
                {
                    Glyph = dev.CategoryGlyph,
                    FontSize = 24,
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(0, 0, 16, 0),
                    Foreground = GetBrush("AccentTextFillColorPrimaryBrush", Windows.UI.Color.FromArgb(255, 0, 120, 215))
                };
                Grid.SetColumn(icon, 0);
                grid.Children.Add(icon);

                var infoPanel = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Spacing = 4 };
                var nameBox = new TextBox
                {
                    Text = dev.ModelName,
                    Header = "设备显示名称 (可自定义)",
                    Width = 260,
                    HorizontalAlignment = HorizontalAlignment.Left
                };
                infoPanel.Children.Add(nameBox);

                var subInfo = new TextBlock
                {
                    Text = $"{dev.BrandName} · {dev.ConnType} · 电量: {dev.Battery}%",
                    FontSize = 11,
                    Foreground = GetBrush("TextFillColorSecondaryBrush", Windows.UI.Color.FromArgb(180, 128, 128, 128))
                };
                infoPanel.Children.Add(subInfo);

                Grid.SetColumn(infoPanel, 1);
                grid.Children.Add(infoPanel);

                var actionPanel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };

                var saveBtn = new Button { Content = "保存名称" };
                saveBtn.Click += (s, e) =>
                {
                    NativeCore.RapooCore_SetCustomName(dev.Id, nameBox.Text);
                };
                actionPanel.Children.Add(saveBtn);

                var pinBtn = new Button
                {
                    Content = dev.IsPinned ? "已置顶" : "置顶",
                    IsEnabled = !dev.IsPinned
                };
                pinBtn.Click += (s, e) =>
                {
                    NativeCore.RapooCore_SetPinned(dev.Id);
                    LoadDevicesPage();
                };
                actionPanel.Children.Add(pinBtn);

                Grid.SetColumn(actionPanel, 2);
                grid.Children.Add(actionPanel);

                card.Child = grid;
                ContentArea.Children.Add(card);
            }
        }

        private void LoadGeneralPage()
        {
            ContentArea.Children.Clear();

            AddHeader("常规与自启");

            // 开机自启动
            bool isAutoStart = CheckAutoStart();
            var autoStartToggle = CreateRightToggleSwitch(isAutoStart);
            autoStartToggle.Toggled += (s, e) =>
            {
                SetAutoStart(autoStartToggle.IsOn);
            };
            ContentArea.Children.Add(CreateSettingCard("开机自动启动", autoStartToggle));

            // 打开日志文件
            var openLogBtn = new Button
            {
                Content = "打开日志文件"
            };
            openLogBtn.Click += (s, e) => OpenLogFile();
            ContentArea.Children.Add(CreateSettingCard("运行日志 (app.log)", openLogBtn));

            // 退出应用
            var exitBtn = new Button
            {
                Content = "退出程序"
            };
            exitBtn.Click += (s, e) =>
            {
                App.ExitApplication();
            };
            ContentArea.Children.Add(CreateSettingCard("退出 Battery Monitor", exitBtn));
        }

        /// <summary>
        /// 用系统默认程序打开原生日志 app.log；文件尚未生成时回退打开日志所在目录。
        /// </summary>
        private void OpenLogFile()
        {
            try
            {
                string dir = AppLog.LogDirectory;
                string appLog = System.IO.Path.Combine(dir, "app.log");
                AppLog.Info("SETTINGS", "用户点击「打开日志文件」，目标=" + appLog);

                if (System.IO.File.Exists(appLog))
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(appLog)
                    {
                        UseShellExecute = true
                    });
                    AppLog.Info("SETTINGS", "已调用系统默认程序打开 app.log");
                    return;
                }

                AppLog.Warn("SETTINGS", "app.log 不存在，改为打开日志目录: " + dir);
                if (!System.IO.Directory.Exists(dir))
                {
                    System.IO.Directory.CreateDirectory(dir);
                }
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("explorer.exe", "\"" + dir + "\"")
                {
                    UseShellExecute = true
                });
            }
            catch (Exception ex)
            {
                AppLog.Error("SETTINGS", "打开日志文件失败", ex);
            }
        }

        private void LoadAboutPage()
        {
            ContentArea.Children.Clear();

            AddHeader("关于 Battery Monitor");

            var aboutCard = new Border
            {
                Background = GetBrush("CardBackgroundFillColorDefaultBrush", Windows.UI.Color.FromArgb(20, 128, 128, 128)),
                BorderBrush = GetBrush("CardStrokeColorDefaultBrush", Windows.UI.Color.FromArgb(30, 128, 128, 128)),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(8),
                Padding = new Thickness(24)
            };

            var stack = new StackPanel { Spacing = 14 };

            var logoPath = System.IO.Path.Combine(AppContext.BaseDirectory, "res", "about-logo.png");
            if (System.IO.File.Exists(logoPath))
            {
                stack.Children.Add(new Microsoft.UI.Xaml.Controls.Image
                {
                    Source = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri(logoPath)),
                    Height = 140,
                    Stretch = Microsoft.UI.Xaml.Media.Stretch.Uniform,
                    HorizontalAlignment = HorizontalAlignment.Left
                });
            }

            stack.Children.Add(new TextBlock
            {
                Text = "Battery Monitor 外设电量监控",
                FontSize = 18,
                FontWeight = Microsoft.UI.Text.FontWeights.SemiBold
            });

            stack.Children.Add(new TextBlock
            {
                Text = "版本: 2.0.0 (WinUI 3 官方云母架构重构版)\n开发架构: Windows App SDK (WinUI 3) + .NET 8 + Native C++ HID Telemetry Core",
                Foreground = GetBrush("TextFillColorSecondaryBrush", Windows.UI.Color.FromArgb(180, 128, 128, 128)),
                FontSize = 13,
                LineHeight = 20
            });

            stack.Children.Add(new TextBlock
            {
                Text = "特性亮点:\n• 100% 官方 Windows 11 云母 (Mica) 与亚克力 (Acrylic) 材质，告别白底与闪烁\n• 任务栏以图标和百分比显示电量，悬停查看设备名称\n• 多设备智能分类显示，支持 DPI、回报率与充电状态实时展现",
                Foreground = GetBrush("TextFillColorTertiaryBrush", Windows.UI.Color.FromArgb(120, 128, 128, 128)),
                FontSize = 12,
                LineHeight = 18
            });

            aboutCard.Child = stack;
            ContentArea.Children.Add(aboutCard);
        }

        private static ToggleSwitch CreateRightToggleSwitch(bool isOn)
        {
            return new ToggleSwitch
            {
                IsOn = isOn,
                OnContent = string.Empty,
                OffContent = string.Empty,
                MinWidth = 0,
                Padding = new Thickness(0),
                Margin = new Thickness(0, 0, -12, 0),
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Center
            };
        }

        private void AddHeader(string title)
        {
            ContentArea.Children.Add(new TextBlock
            {
                Text = title,
                FontSize = 24,
                FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
                Margin = new Thickness(0, 0, 0, 8)
            });
        }

        private Border CreateSettingCard(string title, FrameworkElement actionControl)
        {
            var border = new Border
            {
                Background = GetBrush("CardBackgroundFillColorDefaultBrush", Windows.UI.Color.FromArgb(20, 128, 128, 128)),
                BorderBrush = GetBrush("CardStrokeColorDefaultBrush", Windows.UI.Color.FromArgb(30, 128, 128, 128)),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(6),
                Padding = new Thickness(16, 12, 16, 12)
            };

            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var titleText = new TextBlock
            {
                Text = title,
                FontSize = 13,
                FontWeight = Microsoft.UI.Text.FontWeights.Medium,
                VerticalAlignment = VerticalAlignment.Center
            };

            Grid.SetColumn(titleText, 0);
            grid.Children.Add(titleText);

            actionControl.VerticalAlignment = VerticalAlignment.Center;
            Grid.SetColumn(actionControl, 1);
            grid.Children.Add(actionControl);

            border.Child = grid;
            return border;
        }

        private void SaveRegDword(string name, int value)
        {
            try
            {
                using var key = Registry.CurrentUser.CreateSubKey(@"Software\rapoo-tray");
                key?.SetValue(name, value, RegistryValueKind.DWord);
            }
            catch { }
        }

        private static string FormatBarOffset(int offset)
        {
            if (offset == 0) return "0 px";
            return offset > 0 ? $"向上 {offset} px" : $"向下 {-offset} px";
        }

        private static readonly string[] LegacyRunNames = new[] { "RapooTray", "rapoo-tray" };

        private bool CheckAutoStart()
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RunRegKey, false);
                if (key == null) return false;
                if (key.GetValue(AppRunName) != null) return true;
                foreach (var legacy in LegacyRunNames)
                {
                    if (key.GetValue(legacy) != null) return true;
                }
                return false;
            }
            catch
            {
                return false;
            }
        }

        private void SetAutoStart(bool enable)
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RunRegKey, true);
                if (key != null)
                {
                    foreach (var legacy in LegacyRunNames)
                    {
                        key.DeleteValue(legacy, false);
                    }

                    if (enable)
                    {
                        string exePath = Environment.ProcessPath ?? "";
                        key.SetValue(AppRunName, $"\"{exePath}\"");
                    }
                    else
                    {
                        key.DeleteValue(AppRunName, false);
                    }
                }
            }
            catch { }
        }
    }
}
