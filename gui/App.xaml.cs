using System.Windows;

namespace SizeGui;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        // Runs before StartupUri creates the window, so the first paint already
        // uses the saved palette.
        ThemeService.Initialize();
        base.OnStartup(e);

        DispatcherUnhandledException += (_, args) =>
        {
            MessageBox.Show(args.Exception.Message, "Size", MessageBoxButton.OK, MessageBoxImage.Error);
            args.Handled = true;
        };
    }
}
