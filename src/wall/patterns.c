#include <math.h>

#include "common/app/identity.h"
#include "wall/patterns.h"


static void free_pattern(gpointer data) {
	Pattern *pattern = data;

	g_free(pattern->name);
	g_free(pattern->title);
	g_free(pattern->lines);
	g_free(pattern);
}


static void read_element(GMarkupParseContext *context, const char *element, const char **names, const char **values,
	gpointer data, GError **error) {
	Pattern *pattern = data;

	for (int index = 0; names[index]; index++) {
		if (g_str_equal(element, "svg") && g_str_equal(names[index], "width"))
			pattern->side = g_ascii_strtod(values[index], NULL);
		else if (g_str_equal(element, "path") && g_str_equal(names[index], "stroke-width"))
			pattern->line_width = g_ascii_strtod(values[index], NULL);
		else if (g_str_equal(element, "path") && g_str_equal(names[index], "d"))
			pattern->lines = g_strdup(values[index]);
	}
}


static void read_text(GMarkupParseContext *context, const char *text, gsize length, gpointer data, GError **error) {
	Pattern *pattern = data;

	if (g_strcmp0(g_markup_parse_context_get_element(context), "title") == 0)
		pattern->title = g_strndup(text, length);
}


static Pattern *read_pattern(const char *folder, const char *file) {
	static const GMarkupParser PARSER = {.start_element = read_element, .text = read_text};
	Pattern *pattern = g_new0(Pattern, 1);
	g_autofree char *path = g_build_path("/", folder, file, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) bytes = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
	g_autoptr(GMarkupParseContext) context = g_markup_parse_context_new(&PARSER, 0, pattern, NULL);
	gsize length = 0;
	const char *text = bytes ? g_bytes_get_data(bytes, &length) : NULL;

	pattern->name = g_strndup(file, strcspn(file, "."));
	if (text && g_markup_parse_context_parse(context, text, (gssize)length, &error) && pattern->lines && pattern->title
		&& pattern->side > 0)
		return pattern;
	g_warning("the pattern %s could not be read: %s", file, error ? error->message : "it has no size, title or path");
	free_pattern(pattern);
	return NULL;
}


static int compare_patterns(gconstpointer first, gconstpointer second) {
	return g_strcmp0((*(Pattern *const *)first)->name, (*(Pattern *const *)second)->name);
}


GPtrArray *get_patterns(void) {
	static GPtrArray *patterns;

	if (patterns)
		return patterns;
	g_autofree char *folder = get_resource_path("patterns");
	g_auto(GStrv) files = g_resources_enumerate_children(folder, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
	patterns = g_ptr_array_new_with_free_func(free_pattern);
	for (int index = 0; files && files[index]; index++) {
		Pattern *pattern = read_pattern(folder, files[index]);
		if (pattern)
			g_ptr_array_add(patterns, pattern);
	}
	g_ptr_array_sort(patterns, compare_patterns);
	return patterns;
}


const Pattern *find_pattern(const char *name) {
	GPtrArray *patterns = get_patterns();

	for (guint index = 0; index < patterns->len; index++) {
		const Pattern *pattern = g_ptr_array_index(patterns, index);
		if (g_strcmp0(pattern->name, name) == 0)
			return pattern;
	}
	return patterns->len > 0 ? g_ptr_array_index(patterns, 0) : NULL;
}


GdkTexture *cut_pattern(const Pattern *pattern, const GdkRGBA *color, double scale) {
	int side = (int)lround(pattern->side * scale);
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, side, side);
	cairo_t *cairo = cairo_create(surface);
	g_autoptr(GskPath) lines = gsk_path_parse(pattern->lines);

	gdk_cairo_set_source_rgba(cairo, color);
	cairo_paint(cairo);
	cairo_scale(cairo, side / pattern->side, side / pattern->side);
	cairo_set_operator(cairo, CAIRO_OPERATOR_CLEAR);
	cairo_set_line_width(cairo, pattern->line_width);
	cairo_set_line_cap(cairo, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cairo, CAIRO_LINE_JOIN_ROUND);
	if (lines)
		gsk_path_to_cairo(lines, cairo);
	cairo_stroke(cairo);
	cairo_destroy(cairo);
	cairo_surface_flush(surface);
	gsize stride = (gsize)cairo_image_surface_get_stride(surface);
	g_autoptr(GBytes) bytes = g_bytes_new_with_free_func(cairo_image_surface_get_data(surface), stride * side,
		(GDestroyNotify)cairo_surface_destroy, surface);
	return gdk_memory_texture_new(side, side, GDK_MEMORY_DEFAULT, bytes, stride);
}
