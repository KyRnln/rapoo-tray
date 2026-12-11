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

            // 1. 常驻进度条开关
            var toggleBar = CreateRightToggleSwitch(NativeCore.RapooCore_IsBarEnabled());
            toggleBar.Toggled += (s, e) =>
            {
                NativeCore.RapooCore_SetBarEnabled(toggleBar.IsOn);
                SaveRegDword("ShowTaskbarBar", toggleBar.IsOn ? 1 : 0);
            };
            ContentArea.Children.Add(CreateSettingCard("显示任务栏常驻进度条", toggleBar));

            // 2. 停靠位置
            var posCombo = new ComboBox
            {
                Width = 240,
                SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarPosition(), 0, 2)
            };
            posCombo.Items.Add("靠左侧 (小组件)");
            posCombo.Items.Add("居中空白区域");
            posCombo.Items.Add("靠右侧 (系统托盘)");
            posCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarPosition(posCombo.SelectedIndex);
                SaveRegDword("TaskbarBarPosition", posCombo.SelectedIndex);
            };
            ContentArea.Children.Add(CreateSettingCard("常驻进度条位置", posCombo));

            // 3. 宽度调节
            int curWidth = NativeCore.RapooCore_GetBarWidth();
            var widthSlider = new Slider
            {
                Minimum = 100,
                Maximum = 280,
                StepFrequency = 5,
                Value = curWidth > 0 ? curWidth : 140,
                Width = 200
            };
            var widthValueText = new TextBlock { Text = $"{widthSlider.Value} px", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 0, 0, 0) };
            var widthPanel = new StackPanel { Orientation = Orientation.Horizontal };
            widthPanel.Children.Add(widthSlider);
            widthPanel.Children.Add(widthValueText);

            widthSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                widthValueText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarWidth(val);
                SaveRegDword("TaskbarBarWidth", val);
            };
            ContentArea.Children.Add(CreateSettingCard("进度条宽度调节", widthPanel));

            // 4. 设备图标 (大小调节 + 显示/隐藏开关)
            int curIconSize = NativeCore.RapooCore_GetBarIconSize();
            var iconSizeSlider = new Slider
            {
                Minimum = 12,
                Maximum = 28,
                StepFrequency = 1,
                Value = curIconSize > 0 ? curIconSize : 18,
                Width = 200
            };
            var iconSizeText = new TextBlock
            {
                Text = $"{iconSizeSlider.Value} px",
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(10, 0, 14, 0)
            };
            var showIconToggle = CreateRightToggleSwitch(NativeCore.RapooCore_IsBarShowIcon());
            iconSizeSlider.IsEnabled = showIconToggle.IsOn;

            var iconSizePanel = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                VerticalAlignment = VerticalAlignment.Center
            };
            iconSizePanel.Children.Add(iconSizeSlider);
            iconSizePanel.Children.Add(iconSizeText);
            iconSizePanel.Children.Add(showIconToggle);

            iconSizeSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                iconSizeText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarIconSize(val);
                SaveRegDword("TaskbarBarIconSize", val);
            };
            showIconToggle.Toggled += (s, e) =>
            {
                bool show = showIconToggle.IsOn;
                iconSizeSlider.IsEnabled = show;
                NativeCore.RapooCore_SetBarShowIcon(show);
                SaveRegDword("TaskbarBarShowIcon", show ? 1 : 0);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标", iconSizePanel));

            // 5. 设备图标上下偏移
            int curOffsetY = NativeCore.RapooCore_GetBarIconOffsetY();
            var offsetSlider = new Slider
            {
                Minimum = -8,
                Maximum = 8,
                StepFrequency = 1,
                Value = curOffsetY,
                Width = 200
            };
            var offsetText = new TextBlock { Text = $"{offsetSlider.Value} px", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 0, 0, 0) };
            var offsetPanel = new StackPanel { Orientation = Orientation.Horizontal };
            offsetPanel.Children.Add(offsetSlider);
            offsetPanel.Children.Add(offsetText);

            offsetSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                offsetText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarIconOffsetY(val);
                SaveRegDword("TaskbarBarIconOffsetY", val);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标上下偏移", offsetPanel));

            // 6. 字体文本大小
            int curFontSize = NativeCore.RapooCore_GetBarFontSize();
            var fontSizeSlider = new Slider
            {
                Minimum = 9,
                Maximum = 16,
                StepFrequency = 1,
                Value = curFontSize > 0 ? curFontSize : 11,
                Width = 200
            };
            var fontSizeText = new TextBlock { Text = $"{fontSizeSlider.Value} pt", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 0, 0, 0) };
            var fontSizePanel = new StackPanel { Orientation = Orientation.Horizontal };
            fontSizePanel.Children.Add(fontSizeSlider);
            fontSizePanel.Children.Add(fontSizeText);

            fontSizeSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                fontSizeText.Text = $"{val} pt";
                NativeCore.RapooCore_SetBarFontSize(val);
                SaveRegDword("TaskbarBarFontSize", val);
            };
            ContentArea.Children.Add(CreateSettingCard("字体文本大小", fontSizePanel));

            // 7. 文本与进度条上下间距
            int curSpacing = NativeCore.RapooCore_GetBarSpacing();
            var spacingSlider = new Slider
            {
                Minimum = 0,
                Maximum = 8,
                StepFrequency = 1,
                Value = curSpacing >= 0 ? curSpacing : 2,
                Width = 200
            };
            var spacingText = new TextBlock { Text = $"{spacingSlider.Value} px", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 0, 0, 0) };
            var spacingPanel = new StackPanel { Orientation = Orientation.Horizontal };
            spacingPanel.Children.Add(spacingSlider);
            spacingPanel.Children.Add(spacingText);

            spacingSlider.ValueChanged += (s, e) =>
            {
                int val = (int)e.NewValue;
                spacingText.Text = $"{val} px";
                NativeCore.RapooCore_SetBarSpacing(val);
                SaveRegDword("TaskbarBarSpacing", val);
            };
            ContentArea.Children.Add(CreateSettingCard("进度条上下间距", spacingPanel));

            // 8. 设备图标颜色
            var iconColorCombo = new ComboBox
            {
                Width = 240,
                SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarIconColorMode(), 0, 2)
            };
            iconColorCombo.Items.Add("跟随系统主题 (默认)");
            iconColorCombo.Items.Add("纯黑色");
            iconColorCombo.Items.Add("系统强调色");
            iconColorCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarIconColorMode(iconColorCombo.SelectedIndex);
                SaveRegDword("TaskbarBarIconColor", iconColorCombo.SelectedIndex);
            };
            ContentArea.Children.Add(CreateSettingCard("设备图标颜色", iconColorCombo));

            // 9. 进度条电量颜色
            var barColorCombo = new ComboBox
            {
                Width = 240,
                SelectedIndex = Math.Clamp(NativeCore.RapooCore_GetBarColorMode(), 0, 2)
            };
            barColorCombo.Items.Add("跟随系统主题 (默认)");
            barColorCombo.Items.Add("纯黑色");
            barColorCombo.Items.Add("系统强调色");
            barColorCombo.SelectionChanged += (s, e) =>
            {
                NativeCore.RapooCore_SetBarColorMode(barColorCombo.SelectedIndex);
                SaveRegDword("TaskbarBarColor", barColorCombo.SelectedIndex);
            };
            ContentArea.Children.Add(CreateSettingCard("进度条电量颜色", barColorCombo));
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
                Text = "特性亮点:\n• 100% 官方 Windows 11 云母 (Mica) 与亚克力 (Acrylic) 材质，告别白底与闪烁\n• Windows 11 任务栏常驻电量指示，随心调节宽度、位置、字号与间距\n• 多设备智能分类显示，支持 DPI、回报率与充电状态实时展现",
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
