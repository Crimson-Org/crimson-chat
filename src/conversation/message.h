#pragma once

#include <glib-object.h>

/* What a message carries besides its text */
typedef enum {
	MEDIA_NONE,
	MEDIA_IMAGE,
	MEDIA_VIDEO,
	MEDIA_AUDIO,
	MEDIA_FILE,
} MediaKind;

/* One row of the open chat, as the engine describes it. The engine sends a new one whenever the row changes */
typedef enum {
	MESSAGE_TEXT,
	MESSAGE_CHANGE,
	MESSAGE_DAY,
	MESSAGE_READ_MARKER,
} MessageKind;

#define CRIMSON_TYPE_MESSAGE (crimson_message_get_type())
G_DECLARE_FINAL_TYPE(CrimsonMessage, crimson_message, CRIMSON, MESSAGE, GObject)

struct _CrimsonMessage {
	GObject parent_instance;
	MessageKind kind;
	/* The event ID is empty until the server has the message */
	char *id, *event_id, *sender_id, *sender, *text;
	/* What changed in the chat, where a link to "person:" is whoever it is about, empty for a message */
	char *markup;
	/* One line that stands for the message, such as "Photo" for a picture without words */
	char *summary;
	/* The request of the sender's picture for show_avatar, empty when they have none */
	char *avatar;
	/* The text as it was typed, for a change of it, and as blocks with its formatting and links, an av of
	 * a{sv} with "markup" for Pango, "pictures" and "is-quote", "language" for a block of code, or "row", "column" and
	 * "is-heading" for a cell of a table. A link to "spoiler:" stands for each hidden part, which revealed_blocks shows, empty when nothing hides */
	char *source;
	GVariant *blocks, *revealed_blocks;
	/* Names the message until the server has it, empty after */
	char *transaction;
	/* The event ID of the message this one answers, empty when it answers none */
	char *reply_id;
	/* The thread that a pinned message is in, or empty */
	char *thread_id;
	/* Who wrote the message this one answers and what it said, empty when it answers none */
	char *reply_sender_id, *reply_sender, *reply_text;
	/* The reactions as an av of a{sv} with "key", "count" and "is-own" */
	GVariant *reactions;
	/* The poll as an a{sv} with "question", "voters", "hides-votes", "has-ended" and "answers", an av of a{sv} with
	 * "id", "text", "votes", "is-chosen" and "is-winner", or NULL */
	GVariant *poll;
	/* The web page whose preview shows below the text, or empty */
	char *link;
	/* The place that a map shows, in degrees, with the web page of it, which is empty when there is none */
	char *place_link;
	double latitude, longitude;
	/* The sender was there, so it is no other place they picked */
	gboolean is_place_of_sender;
	/* The place moves along with its sender until this many milliseconds since 1970, or 0 once they stopped */
	gboolean is_live_place;
	gint64 live_until;
	/* When the live place was sent, in milliseconds since 1970 */
	gint64 place_time;
	gint64 thread_replies;
	/* Milliseconds since 1970 */
	gint64 time;
	/* How many bytes of the file of a message on its way went up, and of how many, which is 0 when no file is */
	gint64 upload_sent, upload_total;
	/* Changes that follow each other form a run, which shows as its first one until opened: how many more it then
	 * stands for, and whether a click opens or closes a run */
	gint64 more_changes;
	/* The link to the room that the chat moved from, on the change that tells of it, or empty */
	char *old_room;
	gboolean is_in_run;
	gboolean is_own, is_editable, is_sending, failed, is_edited, is_encrypted_failure;
	/* The text is a few emoji and nothing else, the message is one emoji alone, or the text names the user */
	gboolean is_emoji_only, is_single_emoji, is_mention, is_sticker;
	/* The media is a GIF, which the message only names by its address */
	gboolean is_gif;
	/* Another member has read this message of the user's, or a later one */
	gboolean is_read;
	/* The media and its file name, with its size in bytes and pixels, 0 when unknown. The requests name a preview
	 * to show at once, empty when it has none, and the whole file, for load_media */
	MediaKind media_kind;
	char *media_name, *media_preview, *media_file;
	/* How long a sound plays in milliseconds, 0 when unknown, and its loudness along the way as doubles from 0 to 1,
	 * which only a voice message surely has */
	gint64 media_duration;
	GArray *media_waveform;
	gboolean is_voice;
	gint64 media_size, media_width, media_height;
	/* Whether the message has pictures that the user may hide, whether some of them wait until the user asks for them, and
	 * whether everything in the message waits, so also a video without a preview and the picture of the page it links to */
	gboolean has_pictures, is_hidden, hides_pictures;
};

/* Reads the a{sv} the engine sends for a timeline item */
CrimsonMessage *crimson_message_new(GVariant *fields);
/* Whether the sender of a live place still shares it */
gboolean is_live(CrimsonMessage *message);
/* Writes how long a live place is shared as the text of its message */
void describe_live_place(CrimsonMessage *message);
/* How much of the file went up, such as "10.0 / 25.0 MB" */
char *describe_upload(CrimsonMessage *message);
/* Whether the message is a picture or video that waits until the user asks for it */
gboolean has_hidden_media(CrimsonMessage *message);
/* An emoji alone or a sticker sits on the wall without a bubble, unless a reply or a thread has to go with it */
gboolean is_bare(CrimsonMessage *message);
/* An emoji alone has its time over it */
gboolean is_bare_emoji(CrimsonMessage *message);
/* The request of the custom emoji that the text has, or NULL when it has none or several */
char *find_only_emoji(CrimsonMessage *message);
/* Whether something stands below the text, so the time shows under that instead of beside the words */
gboolean has_line_below_text(CrimsonMessage *message);
