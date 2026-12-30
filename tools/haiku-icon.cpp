/* Embed Blue's existing PNG artwork as the two Tracker bitmap icons. */
#include <AppFileInfo.h>
#include <Application.h>
#include <Bitmap.h>
#include <File.h>
#include <Path.h>
#include <Roster.h>
#include <TranslationUtils.h>
#include <memory>

static bool icon(BAppFileInfo &info, const char *path, icon_size size)
{
	BPath source(path);
	std::unique_ptr<BBitmap> png(BTranslationUtils::GetBitmap(source.Path()));
	if (!png || png->InitCheck() != B_OK)
		return false;
	BBitmap bitmap(png->Bounds(), B_CMAP8);
	return bitmap.InitCheck() == B_OK && bitmap.ImportBits(png.get()) == B_OK &&
	       info.SetIcon(&bitmap, size, false) == B_OK;
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 1;
	BApplication app("application/x-vnd.Blue-IconBuilder");
	BFile file(argv[1], B_READ_WRITE);
	BAppFileInfo info(&file);
	info.SetInfoLocation(B_USE_RESOURCES);
	if (info.InitCheck() != B_OK || info.SetSignature("application/x-vnd.mcbridet-Blue") != B_OK ||
	    info.SetAppFlags(B_MULTIPLE_LAUNCH) != B_OK ||
	    !icon(info, "art/png/blue-16.png", B_MINI_ICON) || !icon(info, "art/png/blue-32.png", B_LARGE_ICON))
		return 1;
	return 0;
}
