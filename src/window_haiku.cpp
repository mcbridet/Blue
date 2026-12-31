/* SDL2 posts window resizes to Haiku's window thread. SDL's software
 * renderer sizes its surface from SDL's new dimensions, but the backing
 * BBitmap comes from the BWindow's bounds. Resize the native window first:
 * SDL can create the surface during SDL_SetWindowSize itself. */
#include <Application.h>
#include <Clipboard.h>
#include <Message.h>
#include <Window.h>
#include <cstdlib>
#include <cstring>

#include "clip.h"

extern "C" void haiku_resize_window(int width, int height)
{
	/* Blue has one SDL window at a time. The file panel runs separately. */
	BWindow *window = be_app ? be_app->WindowAt(0) : nullptr;
	if (!window || !window->Lock())
		return;
	window->ResizeTo(width - 1, height - 1); /* BRect includes the last pixel */
	window->Unlock();
}

/* SDL2's Haiku backend doesn't emit SDL_CLIPBOARDUPDATE. Only ask for
 * the change count until the machine actually requests the text. */
extern "C" unsigned haiku_clipboard_count(void)
{
	return be_clipboard ? be_clipboard->SystemCount() : 0;
}

extern "C" char *haiku_clipboard_text(unsigned *count)
{
	if (!be_clipboard || !be_clipboard->Lock())
		return nullptr;
	char *copy = nullptr;
	const void *bytes;
	ssize_t length;
	BMessage *data = be_clipboard->Data();
	/* text/plain is a byte range, not necessarily NUL-terminated. Keep
	 * the clipboard locked until we have our own copy of that range. */
	if (data && data->FindData("text/plain", B_MIME_TYPE, &bytes, &length) == B_OK &&
	    length > 0 && length <= CLIP_MAX_BYTES) {
		copy = static_cast<char *>(malloc(length + 1));
		if (copy) {
			memcpy(copy, bytes, length);
			copy[length] = '\0';
		}
	}
	*count = be_clipboard->LocalCount();
	be_clipboard->Unlock();
	return copy;
}
