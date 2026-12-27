#pragma once

#include <glib-object.h>

/* The spelling dictionaries that Enchant finds on the computer. It reads and searches its files slowly, so a thread of
 * its own does all that is asked here, one thing after another, and the answers reach the main loop in that order.
 * Whoever asks is kept until then */
typedef void (*DictionaryAnswer)(GObject *asker, char **asked, char **answer);

/* Checks by the dictionaries of these languages from now on, and answers with the tags of those that opened. Each language
 * is its tag, such as sv_SE, and its own name after it. It judges only words in the letters that its name is written in */
void open_dictionaries(const char *const *languages, GObject *asker, DictionaryAnswer answer);
/* Answers with those of the languages that have a dictionary */
void find_dictionaries(const char *const *tags, GObject *asker, DictionaryAnswer answer);
/* Answers with the words that no open dictionary knows. A dot or an apostrophe after a word may belong to it, such as in
 * the German "bzw." */
void find_wrong_words(const char *const *words, GObject *asker, DictionaryAnswer answer);
/* Answers with what the first word, a wrong one, may have meant, the likeliest first. The rest are the words around it,
 * which tell the language it is in */
void suggest_words(const char *const *words, GObject *asker, DictionaryAnswer answer);
/* Knows the word from now on, in every app that uses Enchant */
void add_own_word(const char *word, GObject *asker, DictionaryAnswer answer);
/* The folder of the user where Enchant looks for dictionaries first. The caller frees it */
char *get_dictionary_folder(void);
