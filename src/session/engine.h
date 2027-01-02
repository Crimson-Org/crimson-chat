#pragma once

#include <glib.h>

/* The Matrix engine in src/engine, built from Rust on matrix-rust-sdk. Each event arrives as an a{sv} with its kind
 * under "event", on one of the engine's own threads, and is only lent for the call */
typedef struct Engine Engine;
typedef void (*EngineEventCallback)(GVariant *event, void *data);

/* Opens the account saved in the folder, or reports that none is signed in */
Engine *engine_new(const char *folder, EngineEventCallback callback, void *data);
/* Queues a command, an a{sv} with its kind under "command", which starts after every command sent before it.
 * The kinds and their fields are the Command enum in src/engine/src/lib.rs. A floating command is sunk */
void engine_send(Engine *engine, GVariant *command);
/* Returns once every engine thread has stopped, after which the callback is never called */
void engine_free(Engine *engine);

/* The sound of voice chats comes and goes in blocks of 10 ms with one channel, each in a call of its own. All of these may
 * be called on any thread, and wait for nothing but the work on a block */
#define VOICE_RATE 48000
#define VOICE_BLOCK 480

/* Cleans what the microphone heard and sends it to the voice chat, if there is one */
void voice_take_microphone(Engine *engine, gint16 *samples);
/* Sends what the computer plays to those who see the screen, as it is. Each sample of the left is before one of the right,
 * with VOICE_BLOCK of each */
void voice_take_computer(Engine *engine, const gint16 *samples);
/* What the speakers play next */
void voice_fill_speakers(Engine *engine, gint16 *samples);
/* Cleans a part of a recording, and always the next part of the same one */
void voice_clean_recording(Engine *engine, gint16 *samples);
/* Cleans one voice message while it is recorded, which comes in parts of any size at VOICE_RATE, by what the user chose for
 * voice chats. The sound leaves it VOICE_BLOCK samples later */
typedef struct MessageCleaner MessageCleaner;
MessageCleaner *message_cleaner_new(gboolean removes_noise, gboolean evens_voice);
void message_cleaner_clean(MessageCleaner *cleaner, gint16 *samples, gsize count);
void message_cleaner_free(MessageCleaner *cleaner);
/* The key that opens or closes the microphone */
void voice_set_key(Engine *engine, gboolean is_down);
/* How loud this person in the voice chat is now, or the cleaned microphone for NULL, from -100 for silence to 0 for the
 * loudest sound there is */
float voice_get_loudness(Engine *engine, const char *user);

/* A picture of the user's camera or screen with its planes for light, blue and red in BT.601, where the last two are half as large.
 * It goes to the others while the user shows it. May be called on any thread */
void voice_send_picture(Engine *engine, gboolean is_screen, const guint8 *const *planes, const int *strides, guint width,
	guint height);
/* The newest picture of a camera after a "picture" event with its name, in red, green, blue and a byte without meaning, and
 * how many quarter turns to the right it still needs. NULL when it is no longer there */
GBytes *voice_take_picture(Engine *engine, const char *name, guint *width, guint *height, guint *turns);

/* Whether this build can search for GIFs */
gboolean gifs_are_offered(void);

/* Every emoji of each Unicode group, as aa(sssas): the emoji, its name, its codes with a space between them, and its skin tones */
GVariant *emoji_list(void);

/* What the formatting of this name writes in a message, as (uusuu), or NULL when it changes nothing: the place in the
 * text, how many letters the words take the place of, the words, and what is selected afterwards. Every place counts
 * letters. The names are in src/engine/src/formatting.rs */
GVariant *format_apply(const char *text, guint start, guint end, const char *format);
/* The same for a message about to go out, whose bold and other styles at the cursor may not have ended */
GVariant *format_finish(const char *text, guint cursor);
/* The same for Enter in a list or a quote, and NULL anywhere else */
GVariant *format_continue_line(const char *text, guint cursor);
/* The text as a message that tells what the user does, or NULL when it is one already or has no words */
char *action_write(const char *text);
/* The link around the selection, or what a new one there starts with, as (uuss): its place, how many letters it is long,
 * its words and its address */
GVariant *link_find(const char *text, guint start, guint end);
/* A link as it stands in a message */
char *link_write(const char *words, const char *address);
/* The table around the selection as (uas): how many columns it has, and its cells row by row with the headings first.
 * Without one there it has no columns */
GVariant *table_find(const char *text, guint start, guint end);
/* What such a table writes there, or as a new one below, in the form of format_apply */
GVariant *table_write(const char *text, guint start, guint end, GVariant *table);

/* About how many more letters fit in the message, or how many are too many for a number below zero */
gint64 message_count_left(const char *text, gboolean is_edit, gboolean is_encrypted);

/* What to know about a picture before it is decoded */
typedef enum {
	PICTURE_PLAIN,
	/* The camera was held sideways, which only the file's notes say */
	PICTURE_TURNED,
	PICTURE_TOO_LARGE,
} PictureKind;

PictureKind picture_inspect(GBytes *bytes);
/* Whether the file is a photo or a screenshot, which can go out smaller */
gboolean picture_can_shrink(const char *path);
/* Whether the request is for a picture that the server scales, which stands still */
gboolean picture_is_scaled(const char *request);
/* The request of the same picture as it was sent, for the request of a small one */
char *picture_find_whole(const char *request);

/* A picture that moves. It may change threads, but only one uses it at a time */
typedef struct Animation Animation;

/* Gives NULL for a picture that stands still */
Animation *animation_open(GBytes *bytes);
/* The pixels of the next frame in red, green, blue and alpha, with its size and how long it shows. After the last
 * frame comes the first again. Gives NULL when the frame cannot be read */
GBytes *animation_read_next(Animation *animation, guint *width, guint *height, guint *milliseconds);
void animation_free(Animation *animation);
