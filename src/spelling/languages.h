#pragma once

#include "session/session.h"

typedef enum {
	/* Not yet looked for */
	DICTIONARY_UNKNOWN,
	DICTIONARY_MISSING,
	DICTIONARY_LOADING,
	DICTIONARY_FAILED,
	DICTIONARY_READY,
} DictionaryState;

/* A language that the app can check the spelling of. It emits "changed" */
#define CRIMSON_TYPE_LANGUAGE (crimson_language_get_type())
G_DECLARE_FINAL_TYPE(CrimsonLanguage, crimson_language, CRIMSON, LANGUAGE, GObject)

struct _CrimsonLanguage {
	GObject parent_instance;
	/* Such as sv_SE, by its own name and by its English one */
	char *tag, *name, *english;
	/* Where the collection keeps its dictionary */
	char *files;
	/* Whether the computer is set to it, for its texts or its dates and numbers */
	gboolean is_chosen, is_of_computer;
	DictionaryState dictionary;
};

/* Finds the dictionaries of the languages that the user chose, and loads those that the computer lacks */
void start_spelling(Session *session);
/* Every language as a CrimsonLanguage */
GPtrArray *get_languages(void);
/* What its speakers call the language with this code, such as "sv". The caller frees it */
char *name_language(const char *code);
/* Checks by it or no longer does, and tries again when its dictionary could not be loaded before */
void choose_language(CrimsonLanguage *language, gboolean is_chosen);
/* After the user turned the check on or off */
void apply_spelling_choice(void);
/* What the session tells of a dictionary it loaded */
void follow_dictionary(const char *tag, gboolean is_loaded);
/* Tries again to load those that failed, such as after the network came back */
void load_lost_dictionaries(void);
/* The chosen languages, or what keeps their check from working. The caller frees it */
char *describe_spelling(void);
