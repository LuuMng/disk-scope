using System.Windows;

namespace SizeGui;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        // Language first: the window title and every label read from it during
        // StartupUri, and the CLI is spawned with the matching locale.
        Strings.Initialize(e.Args);
        ScanRunner.CleanupStaleTemp();

        // Runs before StartupUri creates the window, so the first paint already
        // uses the saved palette.
        ThemeService.Initialize();
        base.OnStartup(e);

        DispatcherUnhandledException += (_, args) =>
        {
            var text = string.IsNullOrWhiteSpace(args.Exception.Message)
                ? Strings.UnexpectedError
                : args.Exception.Message;
            MessageBox.Show(text, "Size", MessageBoxButton.OK, MessageBoxImage.Error);
            args.Handled = true;
        };
    }
}
