/* ouprogress: the progress window of our macOS apps' first start (docs/MACOS.md, "First start").
 *
 *   ouprogress <title>            reads lines from stdin:  <percent> TAB <status>   (percent 0 to 100 for the one overall bar;
 *                                 -1 keeps the bar as it is and only changes the status line)
 *
 * The window shows the title, the status line and the bar, and closes when stdin ends (the writer closes its end, or exits).
 * Cancel ends the whole process group it was started in (the setup script and what it runs: curl, the Kit), as the script
 * started it: a non-interactive bash runs its children in its own group. Built universal by scripts/macos/package.sh
 * (mac_launcher, mac_ou_wrap); no Dock icon (an accessory app): the window comes to the front once. */
#import <Cocoa/Cocoa.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

@interface Progress : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(strong) NSWindow *window;
@property(strong) NSTextField *status;
@property(strong) NSProgressIndicator *bar;
@property(copy) NSString *title;
@end

@implementation Progress
- (void)applicationDidFinishLaunching:(NSNotification *)n
{
	NSRect r = NSMakeRect(0, 0, 460, 128);
	self.window = [[NSWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled
	                                            backing:NSBackingStoreBuffered defer:NO];
	self.window.title = self.title;
	self.window.delegate = self;
	NSView *v = self.window.contentView;

	NSTextField *head = [NSTextField labelWithString:[NSString stringWithFormat:@"Setting up %@", self.title]];
	head.font = [NSFont boldSystemFontOfSize:13];
	head.frame = NSMakeRect(20, 92, 420, 18);
	[v addSubview:head];

	self.status = [NSTextField labelWithString:@"Starting…"];
	self.status.frame = NSMakeRect(20, 68, 420, 18);
	self.status.lineBreakMode = NSLineBreakByTruncatingTail;
	[v addSubview:self.status];

	self.bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(20, 44, 420, 20)];
	self.bar.indeterminate = NO;
	self.bar.minValue = 0;
	self.bar.maxValue = 100;
	self.bar.doubleValue = 0;
	[v addSubview:self.bar];

	NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancel:)];
	cancel.frame = NSMakeRect(350, 8, 90, 30);
	cancel.keyEquivalent = @"\033";
	[v addSubview:cancel];

	[self.window center];
	[self.window makeKeyAndOrderFront:nil];
	[NSApp activateIgnoringOtherApps:YES];

	[NSThread detachNewThreadSelector:@selector(readInput) toTarget:self withObject:nil];
}

- (void)readInput
{
	char line[1024];
	while (fgets(line, sizeof line, stdin)) {
		line[strcspn(line, "\r\n")] = 0;
		char *tab = strchr(line, '\t');
		double pct = -1;
		NSString *text = nil;
		if (tab) {
			*tab = 0;
			pct = atof(line);
			text = [NSString stringWithUTF8String:tab + 1];
		} else {
			text = [NSString stringWithUTF8String:line];
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			if (pct >= 0)
				self.bar.doubleValue = pct > 100 ? 100 : pct;
			if (text.length)
				self.status.stringValue = text;
		});
	}
	dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
}

- (void)cancel:(id)sender
{
	signal(SIGTERM, SIG_IGN);           /* (this process lives on to close its window) */
	kill(0, SIGTERM);                   /* the setup script's process group: the script, curl, the Kit */
	[NSApp terminate:nil];
}
@end

int main(int argc, char **argv)
{
	@autoreleasepool {
		signal(SIGPIPE, SIG_IGN);
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
		Progress *p = [Progress new];
		p.title = [NSString stringWithUTF8String:argc > 1 ? argv[1] : "the game"];
		NSApp.delegate = p;
		[NSApp run];
	}
	return 0;
}
