#pragma once

#include <gtk/gtk.h>

G_DECLARE_FINAL_TYPE(CrimsonMessageTable, crimson_message_table, CRIMSON, MESSAGE_TABLE, GtkGrid)

/* Where a cell stands in its table, whose first one is at row 0 and column 0 */
typedef struct {
	int row, column;
	gboolean is_heading;
} CellPlace;

/* A table in a message. The keyboard stops only at its cells with links */
GtkWidget *create_message_table(void);
/* Adds a label from create_pictured_label, once it has its words */
void add_table_cell(CrimsonMessageTable *table, GtkWidget *cell, CellPlace place);
