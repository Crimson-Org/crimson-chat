#pragma once

#include <gtk/gtk.h>

#include "media/media-cache.h"
#include "session/session.h"

/* A window of its own with room for a long message, buttons for its formatting and a preview. It stays with its chat or
 * thread while another one opens. The message goes back to the message field when the window closes, or to the draft of its
 * chat when that is not open */
typedef struct {
	/* Takes what was pasted when it is a file or picture, for the message field of the chat */
	gboolean (*pasted)(GtkTextView *view, ChatAddress address, gpointer data);
	/* The same for files dropped on the window */
	gboolean (*dropped)(GdkFileList *files, ChatAddress address, gpointer data);
	void (*sent)(ChatAddress address, gpointer data);
} LongEditorEvents;

/* Goes on with the message, which is empty for a new one, in a window beside the one that the widget is in */
void open_long_editor(GtkWidget *widget, Session *session, MediaCache *media, ChatAddress address, const Draft *message,
	const LongEditorEvents *events, gpointer data);
/* Brings the window of the chat or thread to the front. Says whether there is one */
gboolean present_long_editor(ChatAddress address);
/* The user is not in the chat any more, so its windows only keep the text for them to copy */
void strand_long_editors(const char *room_id);
/* Takes them off the screen while the app ends, which leaves their messages for the next start */
void withdraw_long_editors(void);
/* Closes all of them and forgets their messages, such as when the user signs out */
void forget_long_editors(void);
