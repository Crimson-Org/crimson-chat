#pragma once

#include <glib.h>

/* The groups of emoji, as Unicode orders them */
#define EMOJI_GROUPS 9
/* The yellow one and the five of Unicode, in the same order for every emoji */
#define SKIN_TONES 6

typedef struct {
	/* Apps know it by its codes, such as thumbsup, which have a space between them. The code of a custom emoji is its text,
	 * with a colon on each side */
	char *text, *name, *codes;
	/* More words that find it, in the language of the app */
	char *words;
	/* The same emoji in each of the SKIN_TONES and then NULL, or only NULL when it has none */
	char **tones;
	/* The requests of the picture of a custom emoji, small and in full size, or NULL for one of Unicode */
	const char *picture, *whole;
} Emoji;

/* Lists the emoji on a thread, since finding out which ones the font can show takes a while. The functions below wait
 * for it */
void start_emoji_list(void);
/* The emoji of a group, of Emoji, without those that the font cannot show */
const GPtrArray *get_emoji_group(guint group);
/* The emoji that match the search, in an array that the caller frees */
GPtrArray *find_emoji(const char *search);
/* Whether a word in the name, the codes or the words of the emoji starts with each word of the search */
gboolean matches_emoji(const Emoji *emoji, const char *search);
/* The emoji of this text, in any skin tone, or NULL */
const Emoji *get_emoji(const char *text);
/* The emoji in the user's own skin tone */
const Emoji *get_toned_emoji(const Emoji *emoji);

/* How well typed letters match an emoji, the best first */
typedef enum {
	EMOJI_WHOLE_CODE,
	EMOJI_CODE_START,
	EMOJI_WORD_START,
	/* The number of them, and no match at all */
	EMOJI_MATCHES,
} EmojiMatch;

EmojiMatch match_emoji_code(const Emoji *emoji, const char *typed);
/* The code as people type it, such as :thumbsup:, or NULL for an emoji without one, which the caller frees */
char *write_emoji_code(const Emoji *emoji);
/* The code over the name, which the caller frees */
char *describe_emoji(const Emoji *emoji);
