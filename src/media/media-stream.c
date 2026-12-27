#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>

#include "media/media-stream.h"


static void close_file(gpointer data) {
	close(GPOINTER_TO_INT(data));
}


static gboolean write_bytes(int file, GBytes *bytes) {
	gsize size;
	const char *data = g_bytes_get_data(bytes, &size);

	for (gsize done = 0; done < size;) {
		gssize written = write(file, data + done, size - done);
		if (written < 0 && errno != EINTR)
			return FALSE;
		done += MAX(written, 0);
	}
	return TRUE;
}


/* GTK plays only files, and what was sent encrypted must not reach the disk, so the file lives in memory */
GtkMediaStream *open_media_stream(GBytes *bytes) {
	int file = memfd_create("media", MFD_CLOEXEC);

	if (file < 0 || !write_bytes(file, bytes)) {
		g_warning("media could not be made ready to play: %s", g_strerror(errno));
		if (file >= 0)
			close(file);
		return NULL;
	}
	g_autofree char *path = g_strdup_printf("/proc/self/fd/%d", file);
	GtkMediaStream *stream = gtk_media_file_new_for_filename(path);
	g_object_set_data_full(G_OBJECT(stream), "file", GINT_TO_POINTER(file), close_file);
	return stream;
}
