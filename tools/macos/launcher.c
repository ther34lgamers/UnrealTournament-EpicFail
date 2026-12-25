/* The main executable of our macOS app bundles (CFBundleExecutable): runs Contents/Resources/launch.sh with /bin/bash and
   the app's arguments. The script does the game's first-start work (finding the player's install, linking its data, the
   settings) and then execs the engine in Contents/MacOS, so the game keeps this process and the app's identity. A Mach-O
   stub rather than the script itself, because a script as the bundle's executable keeps its code signature in extended
   attributes, which zip archives lose. Built universal by the games' package-macos.sh scripts. */
#include <mach-o/dyld.h>
#include <libgen.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char exe[PATH_MAX], real[PATH_MAX], script[PATH_MAX];
	uint32_t size = sizeof exe;
	if (_NSGetExecutablePath(exe, &size) != 0 || !realpath(exe, real)) {
		fprintf(stderr, "launcher: cannot find the app\n");
		return 1;
	}
	snprintf(script, sizeof script, "%s/../Resources/launch.sh", dirname(real));
	char **args = calloc(argc + 2, sizeof *args);
	if (!args)
		return 1;
	args[0] = "/bin/bash";
	args[1] = script;
	for (int i = 1; i < argc; i++)
		args[i + 1] = argv[i];
	execv("/bin/bash", args);
	perror("launcher: /bin/bash");
	return 1;
}
