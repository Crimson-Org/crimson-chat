#include "lang/en.h"
#include "spelling/dictionaries.h"
#include "spelling/languages.h"
#include "spelling/spell-check.h"
#include "widgets/menu-popover.h"

typedef enum {
	WORD_NEW,
	/* The dictionaries have not answered yet */
	WORD_ASKED,
	WORD_RIGHT,
	WORD_WRONG,
} WordState;

typedef struct {
	GtkTextView *field;
	GtkTextBuffer *buffer;
	/* The user changed the text at the cursor, so the word there may not be whole yet */
	gboolean is_writing;
	/* What the menu of the text offers for the word that starts at the mark, or no word once the text changed */
	GMenu *menu;
	GtkTextMark *offered;
	char *offered_word;
	/* Lies behind the word while its corrections show on their own */
	GtkTextTag *highlight;
	gboolean shows_corrections;
} SpellCheck;

/* One for each text */
static GSList *checks;
/* What is known of each word, with the sign after it that may belong to it, and the new ones to ask the dictionaries about */
static GHashTable *words;
static GPtrArray *unknown;
/* Right whatever the dictionaries say, such as a name */
static GHashTable *trusted;


static SpellCheck *get_check(GObject *field) {
	return g_object_get_data(field, "spell-check");
}


static gboolean is_space(const GtkTextIter *place) {
	return g_unichar_isspace(gtk_text_iter_get_char(place));
}


/* The next text without a space in it, up to the limit */
static gboolean find_run(GtkTextIter *start, GtkTextIter *end, const GtkTextIter *limit) {
	while (gtk_text_iter_compare(start, limit) < 0 && is_space(start))
		gtk_text_iter_forward_char(start);
	*end = *start;
	while (gtk_text_iter_compare(end, limit) < 0 && !is_space(end))
		gtk_text_iter_forward_char(end);
	return gtk_text_iter_compare(start, end) < 0;
}


/* What may stand around a word, such as quotes and an emoji, and not what makes it a name, a path or code */
static gboolean is_around_words(gunichar letter) {
	return g_unichar_ispunct(letter) && !g_utf8_strchr("@#/\\`$", -1, letter);
}


/* Some languages have signs within their words, such as the double L of Catalan, which has a dot in its middle, and the
 * quotes of the Hebrew "צה״ל". Persian parts a word with a sign of no width, and Sinhala joins one. A Korean letter on
 * its own is laughter, such as "ㅋㅋㅋ" */
static gboolean is_in_words(gunichar letter) {
	const gunichar MIDDLE_DOT = 0xb7, PARTER = 0x200c, JOINER = 0x200d, FIRST_LONE = 0x3131, LAST_LONE = 0x318e;

	if (letter >= FIRST_LONE && letter <= LAST_LONE)
		return FALSE;
	return g_unichar_isalpha(letter) || g_unichar_ismark(letter) || letter == MIDDLE_DOT || letter == PARTER
		|| letter == JOINER || g_utf8_strchr("'’-\"״׳", -1, letter);
}


/* Narrows a text without spaces to the word it holds. It holds none when anything else than a word is in it, such as in
 * a link, a number, a name with an @ or an emoji between colons */
static gboolean find_word(GtkTextIter *start, GtkTextIter *end) {
	const int FEWEST_LETTERS = 2, MOST_LETTERS = 100;
	int letters = 0;

	while (gtk_text_iter_compare(start, end) < 0 && gtk_text_iter_get_char(start) != ':'
		&& is_around_words(gtk_text_iter_get_char(start)))
		gtk_text_iter_forward_char(start);
	for (GtkTextIter last = *end; gtk_text_iter_compare(start, end) < 0; *end = last) {
		gtk_text_iter_backward_char(&last);
		if (!is_around_words(gtk_text_iter_get_char(&last)))
			break;
	}
	for (GtkTextIter place = *start; gtk_text_iter_compare(&place, end) < 0; gtk_text_iter_forward_char(&place)) {
		if (!is_in_words(gtk_text_iter_get_char(&place)))
			return FALSE;
		letters++;
	}
	return letters >= FEWEST_LETTERS && letters <= MOST_LETTERS;
}


/* The word with the plain signs that every dictionary knows */
static char *read_word(const GtkTextIter *start, const GtkTextIter *end) {
	g_autofree char *text = gtk_text_iter_get_text(start, end);
	GString *word = g_string_new(text);

	g_string_replace(word, "’", "'", 0);
	g_string_replace(word, "׳", "'", 0);
	g_string_replace(word, "״", "\"", 0);
	return g_string_free_and_steal(word);
}


/* The dictionaries also get the dot or apostrophe after the word, which an abbreviation needs */
static WordState look_up(const GtkTextIter *start, const GtkTextIter *end) {
	g_autofree char *bare = read_word(start, end);
	GtkTextIter after = *end;

	if (g_hash_table_contains(trusted, bare))
		return WORD_RIGHT;
	if (g_utf8_strchr(".'’׳", -1, gtk_text_iter_get_char(end)) && !gtk_text_iter_is_end(end))
		gtk_text_iter_forward_char(&after);
	g_autofree char *word = read_word(start, &after);
	WordState state = GPOINTER_TO_INT(g_hash_table_lookup(words, word));
	if (state != WORD_NEW)
		return state;
	g_hash_table_insert(words, g_strdup(word), GINT_TO_POINTER(WORD_ASKED));
	g_ptr_array_add(unknown, g_steal_pointer(&word));
	return WORD_ASKED;
}


static void draw_again(void) {
	for (GSList *item = checks; item; item = item->next)
		gtk_widget_queue_draw(GTK_WIDGET(((SpellCheck *)item->data)->field));
}


static void take_wrong_words(GObject *asker, char **asked, char **wrong) {
	for (char **word = asked; *word; word++)
		g_hash_table_insert(words, g_strdup(*word), GINT_TO_POINTER(WORD_RIGHT));
	for (char **word = wrong; *word; word++)
		g_hash_table_insert(words, g_strdup(*word), GINT_TO_POINTER(WORD_WRONG));
	draw_again();
}


static void ask_unknown(void) {
	if (unknown->len == 0)
		return;
	g_ptr_array_add(unknown, NULL);
	find_wrong_words((const char *const *)unknown->pdata, NULL, take_wrong_words);
	g_ptr_array_set_size(unknown, 0);
}


static gboolean is_being_written(SpellCheck *check, const GtkTextIter *start, const GtkTextIter *end) {
	GtkTextIter cursor;

	gtk_text_buffer_get_iter_at_mark(check->buffer, &cursor, gtk_text_buffer_get_insert(check->buffer));
	return check->is_writing && gtk_text_iter_compare(start, &cursor) < 0 && gtk_text_iter_compare(&cursor, end) <= 0;
}


/* The next wrong word that the user has left. The dictionaries hear of the new words, and the text draws again then */
static gboolean find_wrong_word(GtkTextIter *start, GtkTextIter *end, const GtkTextIter *limit, gpointer data) {
	for (; find_run(start, end, limit); *start = *end) {
		GtkTextIter word_start = *start, word_end = *end;
		if (is_being_written(data, start, end) || !find_word(&word_start, &word_end)
			|| look_up(&word_start, &word_end) != WORD_WRONG)
			continue;
		*start = word_start;
		*end = word_end;
		return TRUE;
	}
	ask_unknown();
	return FALSE;
}


/* What is known of the word that holds the place or ends there, where none is right */
static WordState find_word_at(const GtkTextIter *place, GtkTextIter *start, GtkTextIter *end) {
	GtkTextIter limit;

	*start = *place;
	for (GtkTextIter before = *start; gtk_text_iter_backward_char(&before) && !is_space(&before);)
		*start = before;
	gtk_text_buffer_get_end_iter(gtk_text_iter_get_buffer(place), &limit);
	if (!find_run(start, end, &limit) || !find_word(start, end) || gtk_text_iter_compare(start, place) > 0
		|| gtk_text_iter_compare(place, end) > 0)
		return WORD_RIGHT;
	return look_up(start, end);
}


static void follow_change(GtkTextBuffer *buffer, SpellCheck *check) {
	check->is_writing = TRUE;
	g_clear_pointer(&check->offered_word, g_free);
}


/* GTK tells only of a cursor that moves on its own, not of one that a change takes along */
static void follow_cursor(GtkTextBuffer *buffer, const GtkTextIter *place, GtkTextMark *mark, SpellCheck *check) {
	if (mark != gtk_text_buffer_get_insert(buffer) || !check->is_writing)
		return;
	check->is_writing = FALSE;
	gtk_widget_queue_draw(GTK_WIDGET(check->field));
}


void check_spelling_again(void) {
	if (!words)
		return;
	g_hash_table_remove_all(words);
	draw_again();
}


void trust_words(const GtkTextIter *start, const GtkTextIter *end) {
	for (GtkTextIter word_start = *start, word_end; find_run(&word_start, &word_end, end); word_start = word_end) {
		GtkTextIter run_end = word_end;
		if (find_word(&word_start, &word_end))
			g_hash_table_add(trusted, read_word(&word_start, &word_end));
		word_end = run_end;
	}
}


static void add_word_item(GMenu *section, const char *label, const char *action, const char *word) {
	g_autoptr(GMenuItem) item = g_menu_item_new(label, NULL);

	g_menu_item_set_action_and_target(item, action, "s", word);
	g_menu_append_item(section, item);
}


/* Without any suggestion the first item keeps the word, so a quick Enter never adds a typo to the dictionary */
static void fill_menu(SpellCheck *check, char **suggestions) {
	g_autoptr(GMenu) corrections = g_menu_new();
	g_autoptr(GMenu) adding = g_menu_new();

	for (char **word = suggestions; *word; word++)
		add_word_item(corrections, *word, "spelling.correct", *word);
	if (!suggestions[0])
		add_word_item(corrections, TEXT_NO_CORRECTIONS, "spelling.correct", check->offered_word);
	add_word_item(adding, TEXT_ADD_TO_DICTIONARY, "spelling.add", check->offered_word);
	g_menu_remove_all(check->menu);
	g_menu_append_section(check->menu, NULL, G_MENU_MODEL(corrections));
	g_menu_append_section(check->menu, NULL, G_MENU_MODEL(adding));
}


static WordState find_offered(SpellCheck *check, GtkTextIter *start, GtkTextIter *end) {
	GtkTextIter place;

	if (!check->offered_word)
		return WORD_RIGHT;
	gtk_text_buffer_get_iter_at_mark(check->buffer, &place, check->offered);
	return find_word_at(&place, start, end);
}


/* The user may have written on, clicked another word or left the chat before the answer came */
static gboolean is_still_offered(SpellCheck *check, const char *word) {
	return gtk_widget_get_mapped(GTK_WIDGET(check->field)) && g_strcmp0(word, check->offered_word) == 0;
}


/* The whole menu of the text, with the corrections in it */
static void show_text_menu(GObject *field, char **asked, char **suggestions) {
	SpellCheck *check = get_check(field);
	GtkTextIter start, end;

	if (!is_still_offered(check, asked[0]))
		return;
	if (find_offered(check, &start, &end) == WORD_WRONG)
		fill_menu(check, suggestions);
	gtk_widget_activate_action(GTK_WIDGET(field), "menu.popup", NULL);
}


static void leave_corrections(GtkTextView *field, GtkPopover *popover) {
	SpellCheck *check = get_check(G_OBJECT(field));
	GtkTextIter start, end;

	check->shows_corrections = FALSE;
	gtk_text_buffer_get_bounds(check->buffer, &start, &end);
	gtk_text_buffer_remove_tag(check->buffer, check->highlight, &start, &end);
}


/* Only the corrections, of which Enter takes the first. They open over the message field so that its text stays in sight, and at the
 * word in a larger text */
static void show_corrections(GObject *field, char **asked, char **suggestions) {
	SpellCheck *check = get_check(field);
	GtkWidget *popover;
	GtkTextIter start, end;
	GdkRectangle letter;
	int x, y;

	if (check->shows_corrections || !is_still_offered(check, asked[0])
		|| find_offered(check, &start, &end) != WORD_WRONG)
		return;
	fill_menu(check, suggestions);
	check->shows_corrections = TRUE;
	gtk_text_buffer_apply_tag(check->buffer, check->highlight, &start, &end);
	gtk_text_view_scroll_mark_onscreen(check->field, check->offered);
	gtk_text_view_get_iter_location(check->field, &start, &letter);
	gtk_text_view_buffer_to_window_coords(check->field, GTK_TEXT_WINDOW_WIDGET, letter.x, letter.y, &x, &y);
	popover = create_menu_popover(check->menu);
	gboolean is_large = find_roomy_side(GTK_WIDGET(field), 0) == GTK_POS_BOTTOM;
	GtkPositionType side = is_large ? find_roomy_side(GTK_WIDGET(field), y) : GTK_POS_TOP;
	gtk_popover_set_position(GTK_POPOVER(popover), side);
	g_signal_connect_object(popover, "closed", G_CALLBACK(leave_corrections), field, G_CONNECT_SWAPPED);
	open_popover_at(popover, GTK_WIDGET(field), x, !is_large ? 0 : side == GTK_POS_BOTTOM ? y + letter.height : y);
}


/* The offered word, and after it the words around it, which tell the language of the message */
static char **collect_message_words(SpellCheck *check) {
	g_autoptr(GStrvBuilder) all = g_strv_builder_new();
	GtkTextIter start, end, limit;

	g_strv_builder_add(all, check->offered_word);
	get_shown_text(CRIMSON_WAVY_TEXT(check->field), &start, &limit);
	for (GtkTextIter next; find_run(&start, &end, &limit); start = next) {
		next = end;
		if (find_word(&start, &end))
			g_strv_builder_take(all, read_word(&start, &end));
	}
	return g_strv_builder_end(all);
}


/* Shows the corrections of the word at the place once they are known. Says whether it may be wrong, which the
 * dictionaries tell before they answer with the corrections */
static gboolean offer_corrections(SpellCheck *check, const GtkTextIter *place, DictionaryAnswer show) {
	GtkTextIter start, end;

	if (find_word_at(place, &start, &end) == WORD_RIGHT)
		return FALSE;
	ask_unknown();
	g_free(check->offered_word);
	check->offered_word = read_word(&start, &end);
	gtk_text_buffer_move_mark(check->buffer, check->offered, &start);
	g_auto(GStrv) message = collect_message_words(check);
	suggest_words((const char *const *)message, G_OBJECT(check->field), show);
	return TRUE;
}


/* The menu waits for the corrections, or is left to GTK for a place without a wrong word. A click on selected text is
 * about that text */
static gboolean open_text_menu(SpellCheck *check, const GtkTextIter *place) {
	g_menu_remove_all(check->menu);
	if (gtk_text_buffer_get_has_selection(check->buffer) || !offer_corrections(check, place, show_text_menu))
		return FALSE;
	gtk_text_buffer_place_cursor(check->buffer, place);
	return TRUE;
}


static void press_text(GtkGestureClick *gesture, int count, double x, double y, SpellCheck *check) {
	GtkTextIter place;
	int text_x, text_y;

	gtk_text_view_window_to_buffer_coords(check->field, GTK_TEXT_WINDOW_WIDGET, (int)x, (int)y, &text_x, &text_y);
	gtk_text_view_get_iter_at_location(check->field, &place, text_x, text_y);
	if (!open_text_menu(check, &place))
		return;
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	gtk_widget_grab_focus(GTK_WIDGET(check->field));
}


static gboolean press_menu_key(GtkWidget *field, GVariant *parameter, gpointer data) {
	SpellCheck *check = data;
	GtkTextIter cursor;

	gtk_text_buffer_get_iter_at_mark(check->buffer, &cursor, gtk_text_buffer_get_insert(check->buffer));
	return open_text_menu(check, &cursor);
}


/* The last wrong word up to the cursor, or else the first one after it. It goes through all of them, so each new word is
 * asked about */
static gboolean find_nearest(SpellCheck *check, GtkTextIter *nearest) {
	GtkTextIter start, end, limit, cursor;
	gboolean has_found = FALSE;

	gtk_text_buffer_get_iter_at_mark(check->buffer, &cursor, gtk_text_buffer_get_insert(check->buffer));
	gtk_text_buffer_get_bounds(check->buffer, &start, &limit);
	for (; find_wrong_word(&start, &end, &limit, check); start = end) {
		if (has_found && gtk_text_iter_compare(&start, &cursor) > 0)
			continue;
		*nearest = start;
		has_found = TRUE;
	}
	return has_found;
}


static void fix_nearest(GObject *field, char **asked, char **answer) {
	SpellCheck *check = get_check(field);
	GtkTextIter nearest;

	if (!find_nearest(check, &nearest) || !offer_corrections(check, &nearest, show_corrections))
		gtk_widget_error_bell(GTK_WIDGET(field));
}


/* The word being written counts too. An empty question is answered after all that were asked before it, so every word
 * is known by then */
static gboolean press_fix_key(GtkWidget *field, GVariant *parameter, gpointer data) {
	SpellCheck *check = data;
	GtkTextIter nearest;

	check->is_writing = FALSE;
	gtk_widget_queue_draw(field);
	find_nearest(check, &nearest);
	find_wrong_words((const char *const[]){NULL}, G_OBJECT(field), fix_nearest);
	return GDK_EVENT_STOP;
}


static void correct_word(GSimpleAction *action, GVariant *word, gpointer data) {
	SpellCheck *check = data;
	const char *correction = g_variant_get_string(word, NULL);
	GtkTextIter start, end;

	if (g_strcmp0(correction, check->offered_word) == 0 || find_offered(check, &start, &end) != WORD_WRONG)
		return;
	gtk_text_buffer_begin_user_action(check->buffer);
	gtk_text_buffer_delete(check->buffer, &start, &end);
	gtk_text_buffer_insert(check->buffer, &start, correction, -1);
	gtk_text_buffer_end_user_action(check->buffer);
}


static void follow_added_word(GObject *asker, char **asked, char **answer) {
	check_spelling_again();
}


static void add_word(GSimpleAction *action, GVariant *word, gpointer data) {
	add_own_word(g_variant_get_string(word, NULL), NULL, follow_added_word);
}


static void add_menu(SpellCheck *check) {
	static const GActionEntry ACTIONS[] = {
		{"correct", correct_word, "s", NULL, NULL, {0}},
		{"add", add_word, "s", NULL, NULL, {0}},
	};
	g_autoptr(GSimpleActionGroup) actions = g_simple_action_group_new();
	g_autoptr(GMenu) whole = g_menu_new();
	GtkWidget *field = GTK_WIDGET(check->field);
	GtkGesture *click = gtk_gesture_click_new();
	GtkEventController *keys = gtk_shortcut_controller_new();

	check->menu = g_menu_new();
	g_menu_append_section(whole, NULL, G_MENU_MODEL(check->menu));
	if (gtk_text_view_get_extra_menu(check->field))
		g_menu_append_section(whole, NULL, gtk_text_view_get_extra_menu(check->field));
	gtk_text_view_set_extra_menu(check->field, G_MENU_MODEL(whole));
	g_action_map_add_action_entries(G_ACTION_MAP(actions), ACTIONS, G_N_ELEMENTS(ACTIONS), check);
	gtk_widget_insert_action_group(field, "spelling", G_ACTION_GROUP(actions));
	/* Before the text itself, which would open its menu at once */
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
	g_signal_connect(click, "pressed", G_CALLBACK(press_text), check);
	gtk_widget_add_controller(field, GTK_EVENT_CONTROLLER(click));
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string("Menu|<Shift>F10"), gtk_callback_action_new(press_menu_key, check, NULL)));
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string(SPELLING_FIX_KEY "|F7"), gtk_callback_action_new(press_fix_key, check, NULL)));
	gtk_widget_add_controller(field, keys);
}


static void free_check(gpointer data) {
	SpellCheck *check = data;

	checks = g_slist_remove(checks, check);
	g_signal_handlers_disconnect_by_data(check->buffer, check);
	g_object_unref(check->buffer);
	g_object_unref(check->menu);
	g_free(check->offered_word);
	g_free(check);
}


void add_spell_check(CrimsonWavyText *wavy) {
	const GdkRGBA HIGHLIGHT = {0.878f, 0.106f, 0.141f, 0.25f};
	SpellCheck *check = g_new0(SpellCheck, 1);
	GtkTextIter start;

	if (!words) {
		words = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		unknown = g_ptr_array_new_with_free_func(g_free);
		trusted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	}
	check->field = GTK_TEXT_VIEW(wavy);
	check->buffer = g_object_ref(gtk_text_view_get_buffer(check->field));
	check->highlight = gtk_text_buffer_create_tag(check->buffer, NULL, "background-rgba", &HIGHLIGHT, NULL);
	gtk_text_buffer_get_start_iter(check->buffer, &start);
	check->offered = gtk_text_buffer_create_mark(check->buffer, NULL, &start, TRUE);
	add_menu(check);
	set_wave_finder(wavy, find_wrong_word, check);
	g_signal_connect(check->buffer, "changed", G_CALLBACK(follow_change), check);
	g_signal_connect(check->buffer, "mark-set", G_CALLBACK(follow_cursor), check);
	checks = g_slist_prepend(checks, check);
	g_object_set_data_full(G_OBJECT(wavy), "spell-check", check, free_check);
}
