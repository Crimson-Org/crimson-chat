#include <string.h>

#include "app/preferences.h"
#include "common/app/identity.h"
#include "common/app/language.h"
#include "lang/en.h"
#include "spelling/dictionaries.h"
#include "spelling/languages.h"
#include "spelling/spell-check.h"

G_DEFINE_FINAL_TYPE(CrimsonLanguage, crimson_language, G_TYPE_OBJECT)

/* The section of the list that names the collection, among those of the languages */
#define COLLECTION "Collection"

static guint changed_signal;
static Session *source;
static GPtrArray *languages;
static char *collection;


static void finalize_language(GObject *object) {
	CrimsonLanguage *language = CRIMSON_LANGUAGE(object);

	g_free(language->tag);
	g_free(language->name);
	g_free(language->english);
	g_free(language->files);
	G_OBJECT_CLASS(crimson_language_parent_class)->finalize(object);
}


static void crimson_language_class_init(CrimsonLanguageClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_language;
	changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);
}


static void crimson_language_init(CrimsonLanguage *language) {
}


static void change_dictionary(CrimsonLanguage *language, DictionaryState dictionary) {
	language->dictionary = dictionary;
	g_signal_emit(language, changed_signal, 0);
}


static void read_languages(void) {
	g_autofree char *path = get_resource_path("dictionaries.ini");
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) bytes = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
	g_autoptr(GKeyFile) file = g_key_file_new();

	languages = g_ptr_array_new_with_free_func(g_object_unref);
	if (!bytes || !g_key_file_load_from_bytes(file, bytes, G_KEY_FILE_NONE, &error)) {
		g_warning("the list of languages could not be read: %s", error->message);
		return;
	}
	collection = g_key_file_get_string(file, COLLECTION, "Address", NULL);
	g_auto(GStrv) tags = g_key_file_get_groups(file, NULL);
	for (char **tag = tags; *tag; tag++) {
		if (g_str_equal(*tag, COLLECTION))
			continue;
		CrimsonLanguage *language = g_object_new(CRIMSON_TYPE_LANGUAGE, NULL);
		language->tag = g_strdup(*tag);
		language->name = g_key_file_get_string(file, *tag, "Name", NULL);
		language->english = g_key_file_get_string(file, *tag, "English", NULL);
		language->files = g_key_file_get_string(file, *tag, "Files", NULL);
		g_ptr_array_add(languages, language);
	}
}


GPtrArray *get_languages(void) {
	return languages;
}


static CrimsonLanguage *find_language(const char *tag) {
	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (g_str_equal(language->tag, tag))
			return language;
	}
	return NULL;
}


/* The list starts each language with the country that stands for those without a dictionary of their own */
static CrimsonLanguage *find_nearest_language(const char *code) {
	g_autofree char *start = g_strconcat(code, "_", NULL);
	CrimsonLanguage *same = find_language(code);

	for (guint index = 0; !same && index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (g_str_has_prefix(language->tag, start))
			same = language;
	}
	return same;
}


static gboolean is_same_language(const char *one, const char *other) {
	const char *const ENDS = "_.@";
	gsize length = strcspn(one, ENDS);

	return length == strcspn(other, ENDS) && strncmp(one, other, length) == 0;
}


/* One country is enough for each language, the first that the computer names */
static CrimsonLanguage *note_computer_language(const char *code) {
	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (language->is_of_computer && is_same_language(language->tag, code))
			return language;
	}
	CrimsonLanguage *nearest = find_nearest_language(code);
	if (nearest)
		nearest->is_of_computer = TRUE;
	return nearest;
}


/* Finds the languages that the computer is set to, and returns those that the user most likely writes in: the first one of
 * its texts, since the next ones may only be there to read, those of its dates and numbers, and English */
static GPtrArray *find_computer_languages(void) {
	const char *const ENGLISH = "en";
	g_auto(GStrv) variables = list_computer_variables();
	GPtrArray *written = g_ptr_array_new();

	for (const char *const *name = get_computer_languages(); *name; name++) {
		CrimsonLanguage *language = note_computer_language(*name);
		if (language && written->len == 0)
			g_ptr_array_add(written, language);
	}
	for (char **variable = variables; *variable; variable++) {
		if (!g_str_has_prefix(*variable, "LC_") && !g_str_has_prefix(*variable, "LANG="))
			continue;
		g_auto(GStrv) names = g_get_locale_variants(strchr(*variable, '=') + 1);
		for (char **name = names; *name; name++) {
			CrimsonLanguage *language = note_computer_language(*name);
			if (language)
				g_ptr_array_add(written, language);
		}
	}
	CrimsonLanguage *english = note_computer_language(ENGLISH);
	if (english)
		g_ptr_array_add(written, english);
	return written;
}


char *name_language(const char *code) {
	CrimsonLanguage *language = find_nearest_language(code);
	const char *country = language && !strchr(code, '_') ? strstr(language->name, " (") : NULL;

	if (!language)
		return g_strdup(code);
	return country ? g_strndup(language->name, (gsize)(country - language->name)) : g_strdup(language->name);
}


static void read_choice(void) {
	const char *choice = get_preferences()->spelling_languages;
	g_auto(GStrv) tags = g_strsplit(choice, ",", -1);
	g_autoptr(GPtrArray) written = find_computer_languages();

	if (g_str_equal(choice, SPELLING_OF_COMPUTER)) {
		for (guint index = 0; index < written->len; index++)
			((CrimsonLanguage *)g_ptr_array_index(written, index))->is_chosen = TRUE;
		return;
	}
	for (char **tag = tags; *tag; tag++) {
		CrimsonLanguage *language = find_language(*tag);
		if (language)
			language->is_chosen = TRUE;
	}
}


static void keep_choice(void) {
	g_autoptr(GStrvBuilder) chosen = g_strv_builder_new();

	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (language->is_chosen)
			g_strv_builder_add(chosen, language->tag);
	}
	g_auto(GStrv) tags = g_strv_builder_end(chosen);
	g_free(get_preferences()->spelling_languages);
	get_preferences()->spelling_languages = g_strjoinv(",", tags);
	save_preferences();
}


static void load_missing(CrimsonLanguage *language) {
	g_autofree char *address = g_strconcat(collection, language->files, NULL);
	g_autofree char *folder = get_dictionary_folder();

	change_dictionary(language, DICTIONARY_LOADING);
	load_dictionary(source, language->tag, address, folder);
}


static void follow_opened(GObject *asker, char **asked, char **opened) {
	for (char **tag = asked; *tag; tag += 2) {
		if (!g_strv_contains((const char *const *)opened, *tag))
			change_dictionary(find_language(*tag), DICTIONARY_FAILED);
	}
	check_spelling_again();
}


void apply_spelling_choice(void) {
	g_autoptr(GStrvBuilder) ready = g_strv_builder_new();

	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (!get_preferences()->checks_spelling || !language->is_chosen)
			continue;
		if (language->dictionary == DICTIONARY_READY)
			g_strv_builder_add_many(ready, language->tag, language->name, NULL);
		else if (language->dictionary == DICTIONARY_MISSING)
			load_missing(language);
	}
	g_auto(GStrv) checked = g_strv_builder_end(ready);
	open_dictionaries((const char *const *)checked, NULL, follow_opened);
}


void choose_language(CrimsonLanguage *language, gboolean is_chosen) {
	language->is_chosen = is_chosen;
	change_dictionary(language, language->dictionary == DICTIONARY_FAILED ? DICTIONARY_MISSING : language->dictionary);
	keep_choice();
	apply_spelling_choice();
}


void follow_dictionary(const char *tag, gboolean is_loaded) {
	CrimsonLanguage *language = find_language(tag);

	change_dictionary(language, is_loaded ? DICTIONARY_READY : DICTIONARY_FAILED);
	if (is_loaded)
		apply_spelling_choice();
}


void load_lost_dictionaries(void) {
	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (language->is_chosen && language->dictionary == DICTIONARY_FAILED)
			choose_language(language, TRUE);
	}
}


static void follow_found(GObject *asker, char **tags, char **found) {
	for (char **tag = tags; *tag; tag++)
		change_dictionary(find_language(*tag), g_strv_contains((const char *const *)found, *tag) ? DICTIONARY_READY
			: DICTIONARY_MISSING);
	apply_spelling_choice();
}


char *describe_spelling(void) {
	g_autoptr(GStrvBuilder) chosen = g_strv_builder_new();

	if (!get_preferences()->checks_spelling)
		return g_strdup(TEXT_SPELLING_OFF);
	for (guint index = 0; index < languages->len; index++) {
		CrimsonLanguage *language = g_ptr_array_index(languages, index);
		if (!language->is_chosen)
			continue;
		if (language->dictionary == DICTIONARY_FAILED)
			return g_strdup_printf(TEXT_DICTIONARY_LOST, language->name);
		if (language->dictionary == DICTIONARY_LOADING)
			return g_strdup_printf(TEXT_DICTIONARY_LOADS, language->name);
		g_strv_builder_add(chosen, language->name);
	}
	g_auto(GStrv) names = g_strv_builder_end(chosen);
	return names[0] ? g_strjoinv(", ", names) : g_strdup(TEXT_NO_LANGUAGES);
}


void start_spelling(Session *session) {
	g_autoptr(GStrvBuilder) builder = g_strv_builder_new();

	source = session;
	read_languages();
	read_choice();
	for (guint index = 0; index < languages->len; index++)
		g_strv_builder_add(builder, ((CrimsonLanguage *)g_ptr_array_index(languages, index))->tag);
	g_auto(GStrv) tags = g_strv_builder_end(builder);
	find_dictionaries((const char *const *)tags, NULL, follow_found);
}
