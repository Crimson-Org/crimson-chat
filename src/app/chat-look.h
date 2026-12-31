#pragma once

#include <glib.h>

/* What lies behind the chats, in the order that the settings list them */
typedef enum {
	WALL_GRAIN,
	WALL_SOLID,
	WALL_PATTERN,
	WALL_PICTURE,
	WALL_KINDS,
} WallKind;

/* Colors are as GDK writes them. They run from the start to the end, or the start alone is everywhere */
typedef struct {
	gboolean are_blended;
	char *start, *end;
} LookColors;

/* A picture lies in a file of the app */
typedef struct {
	WallKind kind;
	/* Empty for the color behind the chats that the window of the theme has */
	char *color;
	/* The name of the pattern */
	char *pattern;
	/* In percent. At its full strength a line hides the wall under it */
	int pattern_size, pattern_strength;
	/* From the bottom left to the top right */
	LookColors lines;
} WallChoice;

typedef struct {
	WallChoice wall;
	/* The user's own messages, from the bottom of the chat to the top. */
	LookColors messages;
} ChatLook;

/* What the user can make their own on a theme, each apart from the others, in the order that the settings list them */
typedef enum {
	LOOK_MESSAGES,
	LOOK_WALL,
	LOOK_WALL_COLOR,
	LOOK_PATTERN,
	LOOK_PATTERN_COLORS,
	LOOK_PARTS,
} LookPart;

/* In percent */
#define LEAST_PATTERN_SIZE 50
#define MOST_PATTERN_SIZE 200
#define LEAST_PATTERN_STRENGTH 10

/* What shows: the parts that the user made their own on the theme in use, and the theme for all others. Its colors always
 * have both ends, which are the same without a blend */
const ChatLook *get_chat_look(void);
/* What the user picked on the theme in use, also in parts that are switched off, and what the theme has in parts that
 * never were on. It is there to change in place, before update_chat_look and save_preferences */
ChatLook *get_own_look(void);
gboolean is_own_part(LookPart part);
void set_own_part(LookPart part, gboolean is_own);
/* Works out what shows, after the theme in use or the user's own look changed */
void update_chat_look(void);

/* The own looks of all themes in the settings file */
void read_own_looks(GKeyFile *file);
void write_own_looks(GKeyFile *file);
