#include "common/widgets/loading.h"
#include "common/widgets/smooth-scroll.h"
#include "common/widgets/spacing.h"
#include "emoji/tile-grid.h"
#include "widgets/css-class.h"
#include "widgets/menu-popover.h"

#define GRID_HEIGHT 308
#define TITLE_HEIGHT 44
/* Tiles without a title above them start this far down, as far from the search as a title is from its tiles */
#define UNTITLED_SPACE 10
/* As many as fit, and one more for the two that are cut off during a scroll. No row is lower than a title */
#define ROW_WIDGETS (GRID_HEIGHT / TITLE_HEIGHT + 2)
#define NOWHERE (-1)

/* One line of the grid: a title, or up to a full row of tiles */
typedef struct {
	/* The section that it names, or NO_SECTION for tiles */
	int title;
	gpointer tiles[MOST_TILE_COLUMNS];
	int count, top;
} TileRow;

/* The widgets of one row, which take the next row's place in sight when theirs scrolls out */
typedef struct {
	GtkWidget *box, *title, *section_switch, *buttons[MOST_TILE_COLUMNS];
	int row;
} RowWidgets;

struct TileGrid {
	TileKind kind;
	MediaCache *media;
	gpointer data;
	/* The bar holds the section buttons and the action */
	GtkWidget *box, *search, *pages, *scroller, *view, *none, *waiting, *bar, *bar_scroller;
	RowWidgets row_widgets[ROW_WIDGETS];
	/* Of TileSection, of the GtkWidget that is the button of each, and of the row that each starts at, or NOWHERE while it
	 * does not show */
	GArray *sections, *section_buttons, *section_rows;
	/* Of TileRow */
	GArray *rows;
	int height;
	/* What the arrow keys chose, or NOWHERE */
	int row, column;
	/* The tile that shows in full size, or NULL */
	gpointer held;
	GtkWidget *held_button;
	/* What gets the keyboard once a popover over the grid has closed */
	GtkWidget *keyboard;
};


static GtkAdjustment *get_scroll(TileGrid *grid) {
	return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(grid->scroller));
}


static GtkAdjustment *get_bar_scroll(TileGrid *grid) {
	return gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(grid->bar_scroller));
}


static const TileRow *get_row(TileGrid *grid, int row) {
	return &g_array_index(grid->rows, TileRow, row);
}


static TileSection *get_section(TileGrid *grid, int section) {
	return &g_array_index(grid->sections, TileSection, section);
}


static GtkWidget *get_section_button(TileGrid *grid, int section) {
	return g_array_index(grid->section_buttons, GtkWidget *, section);
}


static int *get_section_row(TileGrid *grid, int section) {
	return &g_array_index(grid->section_rows, int, section);
}


static int get_row_height(TileGrid *grid, const TileRow *row) {
	return row->title != NO_SECTION ? TITLE_HEIGHT : TILE_GRID_WIDTH / grid->kind.columns;
}


static void add_row(TileGrid *grid, TileRow *row) {
	if (grid->rows->len == 0)
		grid->height = row->title != NO_SECTION ? 0 : UNTITLED_SPACE;
	row->top = grid->height;
	grid->height += get_row_height(grid, row);
	g_array_append_vals(grid->rows, row, 1);
}


void add_tiles(TileGrid *grid, int section, const GPtrArray *tiles) {
	const guint columns = (guint)grid->kind.columns;

	if (tiles->len == 0)
		return;
	if (section != NO_SECTION)
		*get_section_row(grid, section) = (int)grid->rows->len;
	if (section != NO_SECTION && !get_section(grid, section)->is_untitled)
		add_row(grid, &(TileRow){.title = section});
	for (guint start = 0; start < tiles->len; start += columns) {
		TileRow row = {.title = NO_SECTION, .count = (int)MIN(tiles->len - start, columns)};
		for (int column = 0; column < row.count; column++)
			row.tiles[column] = g_ptr_array_index(tiles, start + (guint)column);
		add_row(grid, &row);
	}
}


static void mark_chosen(TileGrid *grid) {
	for (int index = 0; index < ROW_WIDGETS; index++) {
		RowWidgets *widgets = &grid->row_widgets[index];
		for (int column = 0; column < grid->kind.columns; column++) {
			set_css_class(widgets->buttons[column], "chosen",
				grid->row != NOWHERE && widgets->row == grid->row && column == grid->column);
		}
	}
}


static void choose_place(TileGrid *grid, int row, int column) {
	grid->row = row;
	grid->column = column;
	if (row != NOWHERE) {
		const TileRow *chosen = get_row(grid, row);
		gtk_adjustment_clamp_page(get_scroll(grid), chosen->top, chosen->top + get_row_height(grid, chosen));
	}
	mark_chosen(grid);
}


static void fill_tile(TileGrid *grid, GtkWidget *button, gpointer tile) {
	gtk_widget_set_visible(button, tile != NULL);
	g_object_set_data(G_OBJECT(button), "tile", tile);
	grid->kind.fill(button, g_object_get_data(G_OBJECT(button), "content"), tile, grid->data);
}


static void show_title(RowWidgets *widgets, const TileSection *section) {
	gboolean has_switch = section && section->switch_text;

	gtk_label_set_text(GTK_LABEL(widgets->title), section ? section->title : "");
	gtk_widget_set_visible(widgets->title, section != NULL);
	gtk_button_set_label(GTK_BUTTON(widgets->section_switch), has_switch ? section->switch_text : "");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widgets->section_switch), has_switch && section->is_on);
	gtk_widget_set_visible(widgets->section_switch, has_switch);
}


static void fill_row(TileGrid *grid, RowWidgets *widgets, int index) {
	const TileRow *row = get_row(grid, index);

	widgets->row = index;
	gtk_fixed_move(GTK_FIXED(grid->view), widgets->box, 0, row->top);
	gtk_widget_set_size_request(widgets->box, TILE_GRID_WIDTH, get_row_height(grid, row));
	show_title(widgets, row->title == NO_SECTION ? NULL : get_section(grid, row->title));
	for (int column = 0; column < grid->kind.columns; column++)
		fill_tile(grid, widgets->buttons[column], row->tiles[column]);
}


/* Each row in sight has its own widgets, and a row that comes into sight takes those of one that left */
static void fill_sight(TileGrid *grid, double top) {
	int count = (int)grid->rows->len, first = 0;

	while (first < count - 1 && get_row(grid, first + 1)->top <= top)
		first++;
	for (int row = first; row < first + ROW_WIDGETS; row++) {
		RowWidgets *widgets = &grid->row_widgets[row % ROW_WIDGETS];
		gtk_widget_set_visible(widgets->box, row < count);
		if (row < count && widgets->row != row)
			fill_row(grid, widgets, row);
	}
	mark_chosen(grid);
}


/* The button of the section at the top of the view is the one held down, and none is during a search */
static void mark_section(TileGrid *grid, double top) {
	int shown = NOWHERE, count = (int)grid->sections->len;

	for (int section = 0; section < count; section++) {
		int row = *get_section_row(grid, section);
		if (row != NOWHERE && get_row(grid, row)->top <= top + TITLE_HEIGHT / 2.0)
			shown = section;
	}
	for (int section = 0; section < count; section++)
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(get_section_button(grid, section)), section == shown);
	if (shown != NOWHERE) {
		double width = gtk_widget_get_width(get_section_button(grid, shown));
		gtk_adjustment_clamp_page(get_bar_scroll(grid), shown * width, (shown + 1) * width);
	}
}


static void follow_scroll(GtkAdjustment *scroll, TileGrid *grid) {
	double top = gtk_adjustment_get_value(scroll);

	fill_sight(grid, top);
	mark_section(grid, top);
	if (grid->kind.show_more && grid->rows->len > 0 && top + 2 * GRID_HEIGHT > grid->height)
		grid->kind.show_more(grid->data);
}


static void forget_rows(TileGrid *grid) {
	g_array_set_size(grid->rows, 0);
	grid->height = 0;
	for (int index = 0; index < ROW_WIDGETS; index++)
		grid->row_widgets[index].row = NOWHERE;
	for (int section = 0; section < (int)grid->section_rows->len; section++)
		*get_section_row(grid, section) = NOWHERE;
}


static gboolean is_searching(TileGrid *grid) {
	return gtk_editable_get_text(GTK_EDITABLE(grid->search))[0] != '\0';
}


void list_tiles_again(TileGrid *grid) {
	GtkAdjustment *scroll = get_scroll(grid);
	gboolean was_empty = grid->rows->len == 0;

	forget_rows(grid);
	grid->kind.list(grid, gtk_editable_get_text(GTK_EDITABLE(grid->search)), grid->data);
	for (int section = 0; section < (int)grid->sections->len; section++)
		gtk_widget_set_sensitive(get_section_button(grid, section),
			is_searching(grid) || *get_section_row(grid, section) != NOWHERE);
	const char *empty_text = grid->kind.describe_empty(is_searching(grid), grid->data);
	gtk_label_set_text(GTK_LABEL(grid->none), empty_text ? empty_text : "");
	gtk_stack_set_visible_child(GTK_STACK(grid->pages),
		grid->rows->len > 0 ? grid->scroller : empty_text ? grid->none : grid->waiting);
	gtk_widget_set_size_request(grid->view, TILE_GRID_WIDTH, grid->height);
	/* A click on a section glides there before the new height is laid out */
	gtk_adjustment_set_upper(scroll, MAX(grid->height, gtk_adjustment_get_page_size(scroll)));
	if (grid->row >= (int)grid->rows->len || (grid->row != NOWHERE && grid->column >= get_row(grid, grid->row)->count))
		grid->row = NOWHERE;
	follow_scroll(scroll, grid);
	/* Enter picks the first that a search finds, also when it comes later */
	if (was_empty && is_searching(grid) && grid->rows->len > 0)
		choose_place(grid, 0, 0);
}


static void follow_search(TileGrid *grid) {
	grid->row = NOWHERE;
	gtk_adjustment_set_value(get_scroll(grid), 0);
	forget_rows(grid);
	list_tiles_again(grid);
}


static void click_tile(GtkWidget *button, TileGrid *grid) {
	grid->kind.pick(button, g_object_get_data(G_OBJECT(button), "tile"), TRUE, grid->data);
}


/* The button of the tile there, or NULL */
static GtkWidget *find_button(GtkWidget *view, double x, double y) {
	GtkWidget *at = gtk_widget_pick(view, x, y, GTK_PICK_DEFAULT);
	GtkWidget *button = at ? gtk_widget_get_ancestor(at, GTK_TYPE_BUTTON) : NULL;

	return button && g_object_get_data(G_OBJECT(button), "tile") ? button : NULL;
}


static GtkWidget *get_popover(TileGrid *grid) {
	return gtk_widget_get_ancestor(grid->box, GTK_TYPE_POPOVER);
}


static void mark_held(TileGrid *grid, GtkWidget *button) {
	if (grid->held_button)
		gtk_widget_remove_css_class(grid->held_button, "held");
	grid->held_button = button;
	if (button)
		gtk_widget_add_css_class(button, "held");
}


/* Between the tiles, the last one stays */
static void show_held(TileGrid *grid, double x, double y) {
	GtkWidget *button = find_button(grid->view, x, y);
	gpointer tile = button ? g_object_get_data(G_OBJECT(button), "tile") : NULL;
	TilePreview preview;

	if (!tile || tile == grid->held)
		return;
	grid->held = tile;
	mark_held(grid, button);
	grid->kind.preview(tile, &preview);
	show_tile_preview(get_popover(grid), grid->media, &preview);
}


/* A finger that stays opens the menu of the tile instead */
static void start_hold(GtkGestureLongPress *press, double x, double y, TileGrid *grid) {
	GdkEvent *event = gtk_gesture_get_last_event(GTK_GESTURE(press), NULL);

	if (event && gdk_device_get_source(gdk_event_get_device(event)) == GDK_SOURCE_TOUCHSCREEN)
		return;
	show_held(grid, x, y);
	/* The button below then takes the press for no click */
	if (grid->held)
		gtk_gesture_set_state(GTK_GESTURE(press), GTK_EVENT_SEQUENCE_CLAIMED);
}


static void move_hold(GtkGestureDrag *drag, double x, double y, TileGrid *grid) {
	double start_x, start_y;

	if (grid->held && gtk_gesture_drag_get_start_point(drag, &start_x, &start_y))
		show_held(grid, start_x + x, start_y + y);
}


static void end_hold(GtkGestureDrag *drag, double x, double y, TileGrid *grid) {
	if (grid->held)
		fade_tile_preview(get_popover(grid));
	grid->held = NULL;
	mark_held(grid, NULL);
}


static void follow_holds(TileGrid *grid) {
	GtkGesture *press = gtk_gesture_long_press_new(), *drag = gtk_gesture_drag_new();

	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
	g_signal_connect(press, "pressed", G_CALLBACK(start_hold), grid);
	g_signal_connect(drag, "drag-update", G_CALLBACK(move_hold), grid);
	g_signal_connect(drag, "drag-end", G_CALLBACK(end_hold), grid);
	gtk_widget_add_controller(grid->view, GTK_EVENT_CONTROLLER(press));
	gtk_widget_add_controller(grid->view, GTK_EVENT_CONTROLLER(drag));
	gtk_gesture_group(drag, press);
}


static void ask_about_tile(GtkWidget *view, double x, double y, gpointer data) {
	TileGrid *grid = data;
	GtkWidget *button = find_button(view, x, y);

	if (button && grid->kind.ask)
		grid->kind.ask(button, g_object_get_data(G_OBJECT(button), "tile"), TRUE, grid->data);
}


/* GTK moves the keyboard out of the panel once a popover in it has closed, so it returns after that */
static void return_keyboard(GtkWidget *popover, GtkWidget *box) {
	TileGrid *grid = g_object_get_data(G_OBJECT(box), "tile-grid");

	if (gtk_widget_get_mapped(box) && grid->keyboard)
		gtk_widget_grab_focus(grid->keyboard);
}


void open_over_tile(TileGrid *grid, GtkWidget *button, GtkWidget *popover) {
	grid->keyboard = gtk_root_get_focus(gtk_widget_get_root(grid->box));
	g_signal_connect_object(popover, "destroy", G_CALLBACK(return_keyboard), grid->box, 0);
	open_popover_at(popover, button, gtk_widget_get_width(button) / 2.0, gtk_widget_get_height(button));
}


typedef struct {
	char *code;
	TileActed acted;
	gpointer data;
} TileOffer;


static void free_offer(gpointer data, GClosure *closure) {
	TileOffer *offer = data;

	g_free(offer->code);
	g_free(offer);
}


/* The tile may go with what the button does, so that comes last */
static void click_offer(GtkButton *button, TileOffer *offer) {
	g_autofree char *code = g_strdup(offer->code);
	TileActed acted = offer->acted;
	gpointer data = offer->data;

	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER)));
	acted(code, data);
}


void offer_over_tile(TileGrid *grid, GtkWidget *tile, const char *label, const char *code, TileActed acted, gpointer data) {
	GtkWidget *popover = gtk_popover_new(), *button = gtk_button_new_with_label(label);
	TileOffer *offer = g_new(TileOffer, 1);

	*offer = (TileOffer){g_strdup(code), acted, data};
	gtk_widget_add_css_class(button, "flat");
	g_signal_connect_data(button, "clicked", G_CALLBACK(click_offer), offer, free_offer, 0);
	gtk_popover_set_child(GTK_POPOVER(popover), button);
	open_over_tile(grid, tile, popover);
}


void leave_keyboard_to(TileGrid *grid, GtkWidget *widget) {
	grid->keyboard = widget;
	gtk_widget_grab_focus(widget);
}


static void click_switch(GtkToggleButton *button, TileGrid *grid) {
	const RowWidgets *widgets = g_object_get_data(G_OBJECT(button), "row-widgets");
	int section = get_row(grid, widgets->row)->title;

	get_section(grid, section)->is_on = gtk_toggle_button_get_active(button);
	grid->kind.switch_section(section, gtk_toggle_button_get_active(button), grid->data);
}


/* An overlay asks for no room, so nothing in a tile can stretch the grid */
static GtkWidget *create_tile_button(TileGrid *grid) {
	GtkWidget *button = gtk_button_new(), *overlay = gtk_overlay_new(), *content = grid->kind.create();

	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), content);
	gtk_button_set_child(GTK_BUTTON(button), overlay);
	g_object_set_data(G_OBJECT(button), "content", content);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, grid->kind.css_class);
	/* The search keeps the keyboard, and its arrow keys choose a tile */
	gtk_widget_set_focusable(button, FALSE);
	g_signal_connect(button, "clicked", G_CALLBACK(click_tile), grid);
	return button;
}


static void add_row_widgets(TileGrid *grid, RowWidgets *widgets) {
	widgets->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	widgets->title = gtk_label_new(NULL);
	gtk_widget_add_css_class(widgets->title, "heading");
	gtk_widget_set_margin_start(widgets->title, SPACING_SNUG);
	gtk_label_set_xalign(GTK_LABEL(widgets->title), 0);
	gtk_label_set_ellipsize(GTK_LABEL(widgets->title), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(widgets->title, TRUE);
	gtk_box_append(GTK_BOX(widgets->box), widgets->title);
	widgets->section_switch = gtk_toggle_button_new();
	gtk_widget_add_css_class(widgets->section_switch, "flat");
	gtk_widget_add_css_class(widgets->section_switch, "section-switch");
	gtk_widget_set_valign(widgets->section_switch, GTK_ALIGN_CENTER);
	gtk_widget_set_focusable(widgets->section_switch, FALSE);
	g_object_set_data(G_OBJECT(widgets->section_switch), "row-widgets", widgets);
	g_signal_connect(widgets->section_switch, "clicked", G_CALLBACK(click_switch), grid);
	gtk_box_append(GTK_BOX(widgets->box), widgets->section_switch);
	for (int column = 0; column < grid->kind.columns; column++) {
		widgets->buttons[column] = create_tile_button(grid);
		gtk_box_append(GTK_BOX(widgets->box), widgets->buttons[column]);
	}
	gtk_fixed_put(GTK_FIXED(grid->view), widgets->box, 0, 0);
}


/* The next row of tiles in the direction, past the titles */
static int find_row(TileGrid *grid, int row, int direction) {
	for (row += direction; row >= 0 && row < (int)grid->rows->len; row += direction)
		if (get_row(grid, row)->title == NO_SECTION)
			return row;
	return NOWHERE;
}


static void step_row(TileGrid *grid, int direction) {
	int row = find_row(grid, grid->row, direction);

	if (row != NOWHERE)
		choose_place(grid, row, MIN(grid->column, get_row(grid, row)->count - 1));
	else if (direction < 0)
		choose_place(grid, NOWHERE, 0);
}


static void step_column(TileGrid *grid, int direction) {
	int column = grid->column + direction, row = grid->row;

	if (column < 0 || column >= get_row(grid, row)->count) {
		row = find_row(grid, row, direction);
		if (row == NOWHERE)
			return;
		column = direction > 0 ? 0 : get_row(grid, row)->count - 1;
	}
	choose_place(grid, row, column);
}


/* A scroll by hand can leave the chosen tile without widgets, so it comes back into sight first */
static GtkWidget *get_chosen_button(TileGrid *grid) {
	choose_place(grid, grid->row, grid->column);
	return grid->row_widgets[grid->row % ROW_WIDGETS].buttons[grid->column];
}


static void ask_about_chosen(TileGrid *grid) {
	grid->kind.ask(get_chosen_button(grid), get_row(grid, grid->row)->tiles[grid->column], FALSE, grid->data);
}


static void pick_chosen(GtkSearchEntry *search, TileGrid *grid) {
	if (grid->row != NOWHERE)
		grid->kind.pick(get_chosen_button(grid), get_row(grid, grid->row)->tiles[grid->column], FALSE, grid->data);
}


/* Left and right move through the tiles once one is chosen, and through the search before that */
static gboolean press_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, TileGrid *grid) {
	gboolean has_chosen = grid->row != NOWHERE;

	if (key == GDK_KEY_Down)
		step_row(grid, 1);
	else if (key == GDK_KEY_Up && has_chosen)
		step_row(grid, -1);
	else if ((key == GDK_KEY_Left || key == GDK_KEY_Right) && has_chosen)
		step_column(grid, key == GDK_KEY_Right ? 1 : -1);
	else if (key == GDK_KEY_Menu && has_chosen && grid->kind.ask)
		ask_about_chosen(grid);
	else
		return GDK_EVENT_PROPAGATE;
	return GDK_EVENT_STOP;
}


static void click_section(GtkButton *button, TileGrid *grid) {
	const guint GLIDE_MILLISECONDS = 240;
	int section = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "section"));

	gtk_editable_set_text(GTK_EDITABLE(grid->search), "");
	choose_place(grid, NOWHERE, 0);
	int row = *get_section_row(grid, section);
	if (row != NOWHERE)
		glide_scroller(GTK_SCROLLED_WINDOW(grid->scroller), row == 0 ? 0 : get_row(grid, row)->top, GLIDE_MILLISECONDS);
}


static GtkWidget *create_section_button(TileGrid *grid, int section) {
	const TileSection *shown = get_section(grid, section);
	GtkWidget *button = gtk_toggle_button_new();

	if (shown->picture)
		gtk_button_set_child(GTK_BUTTON(button), create_icon_picture(grid->media, shown->picture));
	else
		gtk_button_set_icon_name(GTK_BUTTON(button), shown->icon);
	gtk_widget_set_tooltip_text(button, shown->title);
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, shown->title, -1);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "tile-section");
	gtk_widget_set_focus_on_click(button, FALSE);
	g_object_set_data(G_OBJECT(button), "section", GINT_TO_POINTER(section));
	g_signal_connect(button, "clicked", G_CALLBACK(click_section), grid);
	return button;
}


/* One section alone needs no button to find it, though the bar keeps its height */
static void replace_sections(TileGrid *grid) {
	GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	g_array_set_size(grid->sections, 0);
	g_array_set_size(grid->section_buttons, 0);
	grid->kind.add_sections(grid->sections, grid->data);
	g_array_set_size(grid->section_rows, grid->sections->len);
	forget_rows(grid);
	gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
	gtk_widget_set_halign(buttons, GTK_ALIGN_START);
	for (int section = 0; section < (int)grid->sections->len; section++) {
		GtkWidget *button = create_section_button(grid, section);
		g_array_append_val(grid->section_buttons, button);
		gtk_box_append(GTK_BOX(buttons), button);
	}
	set_scroll_child(GTK_SCROLLED_WINDOW(grid->bar_scroller), buttons);
	gtk_widget_set_opacity(grid->bar_scroller, grid->sections->len > 1 ? 1 : 0);
	gtk_widget_set_can_target(grid->bar_scroller, grid->sections->len > 1);
}


/* The wheel goes along the buttons, which have no other way to scroll */
static gboolean scroll_bar(GtkEventControllerScroll *wheel, double across, double down, TileGrid *grid) {
	const double STEP = 48;
	GtkAdjustment *scroll = get_bar_scroll(grid);

	gtk_adjustment_set_value(scroll, gtk_adjustment_get_value(scroll) + (across + down) * STEP);
	return GDK_EVENT_STOP;
}


static GtkWidget *create_bar(TileGrid *grid) {
	GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);

	grid->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	/* As high as the bar of the tab beside it, which may hold more */
	gtk_widget_set_vexpand(grid->bar, TRUE);
	grid->bar_scroller = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(grid->bar_scroller), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_widget_set_hexpand(grid->bar_scroller, TRUE);
	gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
	g_signal_connect(wheel, "scroll", G_CALLBACK(scroll_bar), grid);
	gtk_widget_add_controller(grid->bar_scroller, wheel);
	gtk_box_append(GTK_BOX(grid->bar), grid->bar_scroller);
	return grid->bar;
}


void add_tile_action(TileGrid *grid, GtkWidget *action) {
	gtk_box_append(GTK_BOX(grid->bar), action);
}


static GtkWidget *create_none_label(void) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
	gtk_widget_set_margin_start(label, SPACING_LARGE);
	gtk_widget_set_margin_end(label, SPACING_LARGE);
	gtk_widget_add_css_class(label, "dim-label");
	return label;
}


static GtkWidget *create_scroller(TileGrid *grid) {
	GtkWidget *scroller = gtk_scrolled_window_new();

	grid->view = gtk_fixed_new();
	for (int index = 0; index < ROW_WIDGETS; index++)
		add_row_widgets(grid, &grid->row_widgets[index]);
	follow_menu_presses(grid->view, ask_about_tile, grid);
	follow_holds(grid);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	set_scroll_child(GTK_SCROLLED_WINDOW(scroller), grid->view);
	/* The same size before the grid has any tiles, since GTK closes a popover that outgrows what it opened with */
	gtk_widget_set_size_request(scroller, TILE_GRID_WIDTH, GRID_HEIGHT);
	add_smooth_scrolling(GTK_SCROLLED_WINDOW(scroller));
	lengthen_wheel_steps(GTK_SCROLLED_WINDOW(scroller));
	g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)), "value-changed",
		G_CALLBACK(follow_scroll), grid);
	return scroller;
}


static void stop_search(GtkWidget *search, gpointer data) {
	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(search, GTK_TYPE_POPOVER)));
}


static GtkWidget *create_search(TileGrid *grid) {
	GtkWidget *search = gtk_search_entry_new();
	GtkEventController *keys = gtk_event_controller_key_new();

	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), grid->kind.search_hint);
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), grid);
	gtk_widget_add_controller(search, keys);
	g_signal_connect_swapped(search, "changed", G_CALLBACK(follow_search), grid);
	g_signal_connect(search, "activate", G_CALLBACK(pick_chosen), grid);
	g_signal_connect(search, "stop-search", G_CALLBACK(stop_search), NULL);
	return search;
}


/* Each opening starts over */
static void start_over(GtkWidget *box, TileGrid *grid) {
	replace_sections(grid);
	/* Emptying the search lists every tile by itself */
	if (is_searching(grid))
		gtk_editable_set_text(GTK_EDITABLE(grid->search), "");
	else
		follow_search(grid);
	gtk_widget_grab_focus(grid->search);
}


/* A row takes room for either its title or its tiles, so an empty one has neither */
static void let_go(TileGrid *grid) {
	end_hold(NULL, 0, 0, grid);
	forget_rows(grid);
	grid->row = NOWHERE;
	for (int index = 0; index < ROW_WIDGETS; index++) {
		show_title(&grid->row_widgets[index], NULL);
		for (int column = 0; column < grid->kind.columns; column++)
			fill_tile(grid, grid->row_widgets[index].buttons[column], NULL);
	}
}


static void free_tile_grid(gpointer data) {
	TileGrid *grid = data;

	g_array_unref(grid->rows);
	g_array_unref(grid->sections);
	g_array_unref(grid->section_buttons);
	g_array_unref(grid->section_rows);
	g_free(grid);
}


TileGrid *create_tile_grid(const TileKind *kind, MediaCache *media, gpointer data) {
	TileGrid *grid = g_new0(TileGrid, 1);

	grid->kind = *kind;
	grid->media = media;
	grid->data = data;
	grid->rows = g_array_new(FALSE, FALSE, sizeof(TileRow));
	grid->sections = g_array_new(FALSE, TRUE, sizeof(TileSection));
	grid->section_buttons = g_array_new(FALSE, TRUE, sizeof(GtkWidget *));
	grid->section_rows = g_array_new(FALSE, TRUE, sizeof(int));
	grid->row = NOWHERE;
	grid->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL);
	grid->search = create_search(grid);
	grid->none = create_none_label();
	grid->waiting = create_loading_spinner();
	grid->pages = gtk_stack_new();
	GtkWidget *bar = create_bar(grid);
	grid->scroller = create_scroller(grid);
	gtk_stack_add_child(GTK_STACK(grid->pages), grid->scroller);
	gtk_stack_add_child(GTK_STACK(grid->pages), grid->none);
	gtk_stack_add_child(GTK_STACK(grid->pages), grid->waiting);
	gtk_box_append(GTK_BOX(grid->box), grid->search);
	gtk_box_append(GTK_BOX(grid->box), grid->pages);
	gtk_box_append(GTK_BOX(grid->box), bar);
	g_signal_connect(grid->box, "map", G_CALLBACK(start_over), grid);
	g_signal_connect_swapped(grid->box, "unmap", G_CALLBACK(let_go), grid);
	replace_sections(grid);
	let_go(grid);
	g_object_set_data_full(G_OBJECT(grid->box), "tile-grid", grid, free_tile_grid);
	return grid;
}


GtkWidget *get_tile_grid_widget(TileGrid *grid) {
	return grid->box;
}
