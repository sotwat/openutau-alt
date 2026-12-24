#import "setup_options.h"
#import <Cocoa/Cocoa.h>

@interface SetupDelegate : NSObject <NSApplicationDelegate>
@property NSWindow *window;
@property NSTextField *status;
@property NSProgressIndicator *progress;
@end

@implementation SetupDelegate
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 480, 150)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"OpenUtau・Logic セットアップ";
    self.status = [NSTextField labelWithString:@"オプションを選んで「インストール」を押してください。"];
    self.status.frame = NSMakeRect(24, 83, 432, 40);
    self.status.lineBreakMode = NSLineBreakByWordWrapping;
    [self.window.contentView addSubview:self.status];
    self.progress = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(24, 45, 432, 18)];
    self.progress.indeterminate = YES;
    self.progress.hidden = YES;
    [self.window.contentView addSubview:self.progress];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    NSAlert *options = [[NSAlert alloc] init];
    options.messageText = @"OpenUtau Altをインストール";
    options.informativeText = @"Logic ProとOpenUtauを保存して終了してください。アップデートは自動でインストールされません。\n\nMCPを有効にすると、このMac上のアプリから譜面の読み書きやプラグインの操作ができます。信頼できる環境でのみ有効にしてください。";
    NSView *choices = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 390, 58)];
    NSButton *mcp = [NSButton checkboxWithTitle:@"MCP連携を有効にする" target:nil action:nil];
    NSButton *updates = [NSButton checkboxWithTitle:@"アップデートを自動的に確認" target:nil action:nil];
    SetupOptions defaults = setupOptionsForHome(NSHomeDirectory());
    mcp.state = defaults.mcp;
    updates.state = defaults.updates;
    mcp.frame = NSMakeRect(0,30,390,26);
    updates.frame = NSMakeRect(0,0,390,26);
    [choices addSubview:mcp];
    [choices addSubview:updates];
    options.accessoryView = choices;
    [options addButtonWithTitle:@"インストール"];
    [options addButtonWithTitle:@"キャンセル"];
    if ([options runModal] != NSAlertFirstButtonReturn) { [NSApp terminate:nil]; return; }
    self.status.stringValue = @"OpenUtau Altと中継を配置し、Logic向けのAU音源を検証しています…";
    self.progress.hidden = NO;
    [self.progress startAnimation:nil];
    NSDictionary *settings = @{@"OU_ENABLE_MCP":mcp.state ? @"1":@"0",
                               @"OU_CHECK_UPDATE":updates.state ? @"1":@"0"};
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString *logs = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs"];
        [[NSFileManager defaultManager] createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
        NSString *logPath = [logs stringByAppendingPathComponent:@"OpenUtau-Logic-Setup.log"];
        [[NSFileManager defaultManager] createFileAtPath:logPath contents:nil attributes:nil];
        NSFileHandle *log = [NSFileHandle fileHandleForWritingAtPath:logPath];
        NSTask *task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
        task.arguments = @[[[NSBundle mainBundle].resourcePath stringByAppendingPathComponent:@"install.sh"]];
        NSMutableDictionary *env = [NSProcessInfo.processInfo.environment mutableCopy];
        [env addEntriesFromDictionary:settings];
        task.environment = env;
        task.standardOutput = log;
        task.standardError = log;
        NSError *error = nil;
        BOOL launched = [task launchAndReturnError:&error];
        if (launched) [task waitUntilExit];
        [log closeFile];
        BOOL manualFinder = [[NSString stringWithContentsOfFile:logPath encoding:NSUTF8StringEncoding error:nil] containsString:@"FINDER_DEFAULT_PENDING"];
        BOOL success = launched && task.terminationStatus == 0;
        dispatch_async(dispatch_get_main_queue(), ^{
            [self.progress stopAnimation:nil];
            [self.window orderOut:nil];
            NSAlert *alert = [[NSAlert alloc] init];
            alert.messageText = success ? @"セットアップ完了" : @"セットアップを完了できませんでした";
            if (success) {
                alert.informativeText = @"Finderの「移動」→「ホーム」→「アプリケーション」にOpenUtau Altを配置しました。AUの検証と中継の起動も完了しました。\nLogicが起動中の場合は、プロジェクトを保存して再起動してください。\nLogicの音源スロットでOpenUtau Bridgeを選びます。";
                if (manualFinder) {
                    alert.informativeText = [alert.informativeText stringByAppendingString:@"\n\nUST・USTXの既定アプリを確認できませんでした。必要に応じてFinderで各形式のファイルを選び、⌘I →「このアプリケーションで開く」→ OpenUtau Alt →「すべてを変更」を選びます。"];
                }
                [alert addButtonWithTitle:@"OpenUtau Altを開く"];
                [alert addButtonWithTitle:@"閉じる"];
            } else {
                NSString *details = [NSString stringWithContentsOfFile:logPath encoding:NSUTF8StringEncoding error:nil] ?: error.localizedDescription ?: @"ログを確認してください。";
                if (details.length > 2400) details = [details substringFromIndex:details.length - 2400];
                alert.informativeText = [NSString stringWithFormat:@"%@\n\nログ：%@", details, logPath];
                [alert addButtonWithTitle:@"ログを開く"];
                [alert addButtonWithTitle:@"閉じる"];
            }
            NSModalResponse result = [alert runModal];
            if (result == NSAlertFirstButtonReturn) {
                NSString *target = success ? [NSHomeDirectory() stringByAppendingPathComponent:@"Applications/OpenUtau Alt.app"] : logPath;
                [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:target]];
            }
            [NSApp terminate:nil];
        });
    });
}
@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        SetupDelegate *delegate = [[SetupDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
