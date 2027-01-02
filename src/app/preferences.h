#pragma once

#include <glib.h>

#include "common/themes/look.h"

/* What puts a dot on the tray icon */
typedef enum {
	TRAY_DOT_NOTHING,
	/* What waits for the user alone: a mention, a direct message or an invite */
	TRAY_DOT_WANTED,
	TRAY_DOT_ANY,
} TrayDot;

/* What tells that someone has read a message */
typedef enum {
	/* Marks in the user's own messages */
	SEEN_CHECKS,
	/* A picture of each person under the newest message that they read */
	SEEN_PICTURES,
	/* The pictures in chats of more than two people, and the marks between two */
	SEEN_PICTURES_IN_ROOMS,
} SeenSign;

/* What can happen in a chat besides messages, where the user chooses which kinds show */
typedef enum {
	CHANGE_MEMBERS,
	CHANGE_NAMES,
	CHANGE_PICTURES,
	CHANGE_CHAT,
	CHANGE_PINS,
	CHANGE_SETTINGS,
	CHANGE_DELETED,
	CHANGE_KINDS,
} ChangeKind;

/* What voice chats and voice messages use */
typedef enum {
	MEDIA_MICROPHONE,
	MEDIA_SPEAKERS,
	MEDIA_CAMERA,
	MEDIA_KINDS,
} MediaDeviceKind;

/* What opens the microphone in a voice chat, where the key does the rest */
typedef enum {
	TALK_WITH_VOICE,
	TALK_WHILE_HELD,
	TALK_WHEN_SWITCHED,
	TALK_UNLESS_HELD,
} TalkWay;

/* In decibels below the loudest sound there is. The microphone opens for a voice above it */
#define LEAST_TALK_LIMIT (-80)
#define FIRST_TALK_LIMIT (-45)
#define MOST_TALK_LIMIT (-10)

/* Until the user picks a device, and once they leave it to the computer */
#define MEDIA_NOT_PICKED ""
#define MEDIA_OF_COMPUTER "computer"

/* Until the user picks one */
#define LANGUAGE_OF_COMPUTER ""

/* The font that comes with the app, which has it until the user picks another */
#define FONT_OF_APP "Open Sans"
#define FONT_OF_COMPUTER ""

/* In pixels */
#define LEAST_FONT_SIZE 12
#define FIRST_FONT_SIZE 16
#define MOST_FONT_SIZE 20

/* Until the user picks the languages */
#define SPELLING_OF_COMPUTER "computer"

/* Until the user picks a skin tone */
#define NO_SKIN_TONE (-1)

/* The overlay lies at one of the places of a grid on the screen, from the top left to the bottom right */
#define OVERLAY_SIDES 3
#define OVERLAY_PLACES (OVERLAY_SIDES * OVERLAY_SIDES)
#define OVERLAY_MIDDLE_LEFT OVERLAY_SIDES
/* The one that the desktop picks */
#define OVERLAY_ANY_SCREEN ""
#define MOST_OVERLAY_PEOPLE 20
#define MOST_OVERLAY_STAY 10
#define LEAST_OVERLAY_SIZE 50
#define MOST_OVERLAY_SIZE 200
#define LEAST_OVERLAY_STRENGTH 20

typedef enum {
	OVERLAY_NAMES_ALWAYS,
	OVERLAY_NAMES_WHILE_TALKING,
	OVERLAY_NAMES_NEVER,
} OverlayNames;

/* How those look who do not talk now */
typedef enum {
	OVERLAY_QUIET_BOTH,
	OVERLAY_QUIET_GRAY,
	OVERLAY_QUIET_DIMMED,
	OVERLAY_QUIET_NORMAL,
	OVERLAY_QUIET_HIDDEN,
} OverlayQuiet;

/* How those who talk show over other windows */
typedef struct {
	int place;
	/* To the edges of the screen, in percent of the longest one */
	int distance;
	/* The name of its connector, such as "DP-1", or OVERLAY_ANY_SCREEN */
	char *screen;
	gboolean shows_own, runs_across, has_names_below, shows_last_first;
	int most_people;
	/* How long a person stays after they stopped talking, in seconds */
	int stay;
	OverlayNames names;
	OverlayQuiet quiet;
	/* In percent, where the last one is of the whole overlay */
	int size, background_strength, strength;
	/* Without own colors it has those of the theme */
	gboolean has_own_colors;
	char *ring, *background, *text;
} OverlayLook;

/* The user's choices for the app on this computer, while the account's own choices live on the server */
typedef struct {
	/* The language of the app, such as "sv", or LANGUAGE_OF_COMPUTER */
	char *language;
	AppLook look;
	/* The name of a font family, or FONT_OF_COMPUTER */
	char *font;
	int font_size;
	gboolean closes_to_tray, starts_at_login;
	TrayDot tray_dot;
	/* Enter sends a message rather than starting a new line in it */
	gboolean enter_sends;
	gboolean checks_spelling;
	/* The first picture that waits goes out exactly as it is, rather than smaller */
	gboolean sends_full_quality;
	/* The languages of the check, such as "en_US,sv_SE", or SPELLING_OF_COMPUTER */
	char *spelling_languages;
	/* The low priority chats have a row among the spaces rather than a page of their own */
	gboolean shows_low_priority_row;
	/* The chat list leaves out the rooms to join in a space, which the info of the space lists too */
	gboolean hides_more_rooms;
	/* The places among the spaces in the sidebar of the chats in no space and of the low priority chats, which the
	 * server cannot keep, as it does the order of the spaces */
	int chats_place, low_priority_place;
	/* Which kinds of change the chats show between the messages */
	gboolean shows_changes[CHANGE_KINDS];
	SeenSign seen_sign;
	gboolean shows_notifications, shows_message_text, plays_sounds, plays_in_open_chat;
	/* In percent */
	int volume;
	/* Each the name of a sound of the app, the path of a file of the user's own, or empty for silence */
	char *message_sound, *mention_sound, *call_sound;
	/* Each the name of a device by PipeWire or PulseAudio, MEDIA_OF_COMPUTER or MEDIA_NOT_PICKED */
	char *media_devices[MEDIA_KINDS];
	TalkWay talk_way;
	int talk_limit;
	/* How loud other people are, by user ID and in percent, such as "@bob:example.org=150 @carol:example.org=80" */
	char *person_volumes;
	/* The noise goes out of the user's voice, and a quiet one gets louder */
	gboolean removes_noise, evens_voice;
	gboolean shows_overlay;
	OverlayLook overlay;
	gboolean shows_online, sends_receipts, sends_typing;
	/* The place among the tones of each emoji of the one picked last, or NO_SKIN_TONE */
	int skin_tone;
	/* The server reads the pages that messages link to, which tells it the links of an encrypted chat */
	gboolean previews_links, previews_encrypted_links;
	/* GIFs of KLIPY, to send and in chats */
	gboolean shows_gifs;
	/* Maps of OpenStreetMap for the places in chats */
	gboolean shows_maps;
	/* MatrixRooms.info finds the public rooms of other servers */
	gboolean searches_everywhere;
	/* The spaces whose rooms to join are folded away, by their IDs, with commas between */
	char *folded_spaces;
} Preferences;

Preferences *get_preferences(void);
void load_preferences(void);
/* The language that the user had picked as the app started */
const char *get_started_language(void);
/* Saves the choices after the app changed them in place */
void save_preferences(void);
gboolean is_space_folded(const char *space_id);
/* Saves it too */
void set_space_folded(const char *space_id, gboolean is_folded);
/* Puts the themes and their looks and the font back to what they are until the user changes them, and saves that */
void reset_theme(void);
void reset_overlay(void);
