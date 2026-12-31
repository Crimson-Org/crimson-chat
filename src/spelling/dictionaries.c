#include <enchant.h>
#include <gst/gst.h>
#include <string.h>

#include "spelling/dictionaries.h"

typedef char **(*DictionaryWork)(char **asked);

typedef struct {
	DictionaryWork work;
	GObject *asker;
	DictionaryAnswer answer;
	char **asked, **found;
} Job;

typedef struct {
	EnchantDict *words;
	GUnicodeScript letters;
	/* Turkish parts a name from its ending with an apostrophe, such as in Ankara'ya, which its dictionary lacks */
	gboolean has_loose_endings;
} Dictionary;

/* Only the thread of the dictionaries touches these. The second holds a Dictionary for each language */
static EnchantBroker *broker;
static GArray *opened;


static void free_job(gpointer data) {
	Job *job = data;

	g_clear_object(&job->asker);
	g_strfreev(job->asked);
	g_strfreev(job->found);
	g_free(job);
}


static gboolean deliver_answer(gpointer data) {
	Job *job = data;

	job->answer(job->asker, job->asked, job->found);
	return G_SOURCE_REMOVE;
}


static void run_job(gpointer data, gpointer unused) {
	Job *job = data;

	/* Waits until GStreamer has started, since the two must not claim the IDs of their types at the same moment */
	gst_init_check(NULL, NULL, NULL);
	job->found = job->work(job->asked);
	g_idle_add_full(G_PRIORITY_DEFAULT, deliver_answer, job, free_job);
}


static void ask(DictionaryWork work, const char *const *texts, GObject *asker, DictionaryAnswer answer) {
	static GThreadPool *thread;
	Job *job = g_new0(Job, 1);

	if (!thread)
		thread = g_thread_pool_new(run_job, NULL, 1, FALSE, NULL);
	*job = (Job){work, asker ? g_object_ref(asker) : NULL, answer, g_strdupv((char **)texts), NULL};
	g_thread_pool_push(thread, job, NULL);
}


static void close_dictionaries(void) {
	if (!broker)
		return;
	for (guint index = 0; index < opened->len; index++)
		enchant_broker_free_dict(broker, g_array_index(opened, Dictionary, index).words);
	g_array_unref(opened);
	enchant_broker_free(broker);
}


static char **open_now(char **languages) {
	g_autoptr(GStrvBuilder) found = g_strv_builder_new();

	close_dictionaries();
	broker = enchant_broker_init();
	opened = g_array_new(FALSE, FALSE, sizeof(Dictionary));
	for (char **language = languages; *language; language += 2) {
		const char *tag = language[0], *name = language[1];
		Dictionary dictionary = {enchant_broker_request_dict(broker, tag), g_unichar_get_script(g_utf8_get_char(name)),
			g_str_has_prefix(tag, "tr_")};
		if (!dictionary.words) {
			g_warning("the dictionary of %s did not open: %s", tag, enchant_broker_get_error(broker));
			continue;
		}
		g_array_append_val(opened, dictionary);
		g_strv_builder_add(found, tag);
	}
	return g_strv_builder_end(found);
}


/* A broker of its own also finds what came after the other one began */
static char **find_now(char **tags) {
	EnchantBroker *finder = enchant_broker_init();
	g_autoptr(GStrvBuilder) found = g_strv_builder_new();

	for (char **tag = tags; *tag; tag++) {
		if (enchant_broker_dict_exists(finder, *tag))
			g_strv_builder_add(found, *tag);
	}
	enchant_broker_free(finder);
	return g_strv_builder_end(found);
}


/* A word that the dictionary failed on counts as known */
static gboolean knows(const Dictionary *dictionary, const char *word) {
	const char *last = g_utf8_find_prev_char(word, word + strlen(word));
	const char *ending = dictionary->has_loose_endings ? strchr(word, '\'') : NULL;

	return enchant_dict_check(dictionary->words, word, -1) <= 0
		|| (last && strchr(".'", *last) && enchant_dict_check(dictionary->words, word, last - word) <= 0)
		|| (ending && ending > word && enchant_dict_check(dictionary->words, word, ending - word) <= 0);
}


static gboolean can_judge(const Dictionary *dictionary, const char *word) {
	return dictionary->letters == g_unichar_get_script(g_utf8_get_char(word));
}


static gboolean is_wrong(const char *word) {
	gboolean is_judged = FALSE;

	for (guint index = 0; index < opened->len; index++) {
		const Dictionary *dictionary = &g_array_index(opened, Dictionary, index);
		if (!can_judge(dictionary, word))
			continue;
		if (knows(dictionary, word))
			return FALSE;
		is_judged = TRUE;
	}
	return is_judged;
}


static char **check_now(char **words) {
	g_autoptr(GStrvBuilder) wrong = g_strv_builder_new();

	for (char **word = words; broker && *word; word++) {
		if (is_wrong(*word))
			g_strv_builder_add(wrong, *word);
	}
	return g_strv_builder_end(wrong);
}


/* The suggestions of every language, where each gives its likeliest before any gives its next one */
static GPtrArray *collect_suggestions(const char *word) {
	GPtrArray *all = g_ptr_array_new_with_free_func(g_free);
	gboolean has_more = TRUE;
	g_autofree char ***lists = g_new0(char **, opened->len);
	g_autofree size_t *lengths = g_new0(size_t, opened->len);

	for (guint index = 0; index < opened->len; index++) {
		const Dictionary *dictionary = &g_array_index(opened, Dictionary, index);
		if (can_judge(dictionary, word))
			lists[index] = enchant_dict_suggest(dictionary->words, word, -1, &lengths[index]);
	}
	for (size_t place = 0; has_more; place++) {
		has_more = FALSE;
		for (guint index = 0; index < opened->len; index++) {
			if (!lists[index] || place >= lengths[index])
				continue;
			has_more = TRUE;
			if (!g_ptr_array_find_with_equal_func(all, lists[index][place], g_str_equal, NULL))
				g_ptr_array_add(all, g_strdup(lists[index][place]));
		}
	}
	for (guint index = 0; index < opened->len; index++) {
		if (lists[index])
			enchant_dict_free_string_list(g_array_index(opened, Dictionary, index).words, lists[index]);
	}
	return all;
}


static char *drop_doubles(const char *word) {
	g_autofree char *folded = g_utf8_casefold(word, -1);
	GString *single = g_string_new(NULL);
	gunichar last = 0;

	for (const char *place = folded; *place; place = g_utf8_next_char(place)) {
		if (g_utf8_get_char(place) != last)
			g_string_append_unichar(single, g_utf8_get_char(place));
		last = g_utf8_get_char(place);
	}
	return g_string_free_and_steal(single);
}


/* People mostly forget to double a letter, or double one too many, and seldom get the first letter wrong. Among 654 real
 * typos this puts the right word first for 75 of 100, and the order of the dictionary does for 69 */
static int rate_suggestion(const char *wrong, const char *suggestion) {
	g_autofree char *written = drop_doubles(wrong);
	g_autofree char *meant = drop_doubles(suggestion);

	if (g_str_equal(written, meant))
		return 0;
	return g_utf8_get_char(written) == g_utf8_get_char(meant) ? 1 : 2;
}


static int count_known(const Dictionary *dictionary, char **words) {
	int count = 0;

	for (char **word = words; *word; word++)
		count += can_judge(dictionary, *word) && knows(dictionary, *word);
	return count;
}


static int compare_by_known(gconstpointer first, gconstpointer second, gpointer words) {
	return count_known(second, words) - count_known(first, words);
}


/* The language of the message goes first, which is the one that knows the most of its other words. Someone who writes in
 * two languages then gets the right word first about as often as someone who writes in one */
static char **suggest_now(char **asked) {
	const int WORST_RATING = 2, MOST = 5;

	g_array_sort_with_data(opened, compare_by_known, asked + 1);
	g_autoptr(GPtrArray) all = collect_suggestions(asked[0]);
	g_autoptr(GStrvBuilder) best = g_strv_builder_new();
	int count = 0;

	for (int rating = 0; rating <= WORST_RATING; rating++) {
		for (guint index = 0; index < all->len && count < MOST; index++) {
			const char *suggestion = g_ptr_array_index(all, index);
			if (rate_suggestion(asked[0], suggestion) != rating)
				continue;
			g_strv_builder_add(best, suggestion);
			count++;
		}
	}
	return g_strv_builder_end(best);
}


static char **add_now(char **words) {
	for (guint index = 0; index < opened->len; index++)
		enchant_dict_add(g_array_index(opened, Dictionary, index).words, words[0], -1);
	return NULL;
}


void open_dictionaries(const char *const *languages, GObject *asker, DictionaryAnswer answer) {
	ask(open_now, languages, asker, answer);
}


void find_dictionaries(const char *const *tags, GObject *asker, DictionaryAnswer answer) {
	ask(find_now, tags, asker, answer);
}


void find_wrong_words(const char *const *words, GObject *asker, DictionaryAnswer answer) {
	ask(check_now, words, asker, answer);
}


void suggest_words(const char *const *words, GObject *asker, DictionaryAnswer answer) {
	ask(suggest_now, words, asker, answer);
}


void add_own_word(const char *word, GObject *asker, DictionaryAnswer answer) {
	ask(add_now, (const char *const[]){word, NULL}, asker, answer);
}


char *get_dictionary_folder(void) {
	return g_build_filename(g_get_user_config_dir(), "enchant", "hunspell", NULL);
}
