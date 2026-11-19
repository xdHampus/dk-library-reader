// The stroked icons, drawn in a 24-unit box like an icon font.
#include <array>
#include <cmath>

#include "draw.h"

void icon(cairo_t* cr, Icon ic, double x, double y, double sz, bool heavy) {
    cairo_save(cr);
    cairo_new_path(cr);  // pango leaves a current point behind; don't join to it
    cairo_translate(cr, x, y);
    cairo_scale(cr, sz / 24.0, sz / 24.0);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, heavy ? 2.4 : 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    switch (ic) {
    case Icon::Home:
        cairo_move_to(cr, 3, 11); cairo_line_to(cr, 12, 3); cairo_line_to(cr, 21, 11);
        cairo_move_to(cr, 5.5, 9); cairo_line_to(cr, 5.5, 21); cairo_line_to(cr, 18.5, 21); cairo_line_to(cr, 18.5, 9);
        cairo_move_to(cr, 10, 21); cairo_line_to(cr, 10, 15); cairo_line_to(cr, 14, 15); cairo_line_to(cr, 14, 21);
        break;
    case Icon::Search:
        cairo_arc(cr, 10.5, 10.5, 6.5, 0, 2 * M_PI);
        cairo_move_to(cr, 15.5, 15.5); cairo_line_to(cr, 21, 21);
        break;
    case Icon::Book:
        cairo_move_to(cr, 12, 6); cairo_curve_to(cr, 9, 4, 5, 4, 2.5, 5); cairo_line_to(cr, 2.5, 19);
        cairo_curve_to(cr, 5, 18, 9, 18, 12, 20); cairo_curve_to(cr, 15, 18, 19, 18, 21.5, 19);
        cairo_line_to(cr, 21.5, 5); cairo_curve_to(cr, 19, 4, 15, 4, 12, 6); cairo_line_to(cr, 12, 20);
        break;
    case Icon::Person:
        cairo_arc(cr, 12, 8, 4, 0, 2 * M_PI);
        cairo_move_to(cr, 4, 21); cairo_curve_to(cr, 4, 15, 20, 15, 20, 21);
        break;
    case Icon::Back:
        cairo_move_to(cr, 15, 4); cairo_line_to(cr, 7, 12); cairo_line_to(cr, 15, 20);
        break;
    case Icon::Prev:
        cairo_move_to(cr, 15, 5); cairo_line_to(cr, 8, 12); cairo_line_to(cr, 15, 19);
        break;
    case Icon::Next:
        cairo_move_to(cr, 9, 5); cairo_line_to(cr, 16, 12); cairo_line_to(cr, 9, 19);
        break;
    case Icon::Menu:
        for (double cy : std::array<double, 3>{5.0, 12.0, 19.0}) { cairo_new_sub_path(cr); cairo_arc(cr, 12, cy, 1.6, 0, 2 * M_PI); }
        cairo_fill(cr);
        break;
    case Icon::Check:
        cairo_move_to(cr, 4, 12.5); cairo_line_to(cr, 9.5, 18); cairo_line_to(cr, 20, 6);
        break;
    case Icon::Close:
        cairo_move_to(cr, 5, 5); cairo_line_to(cr, 19, 19);
        cairo_move_to(cr, 19, 5); cairo_line_to(cr, 5, 19);
        break;
    case Icon::Calendar:
        cairo_rectangle(cr, 3.5, 5, 17, 15.5);
        cairo_move_to(cr, 3.5, 10); cairo_line_to(cr, 20.5, 10);
        cairo_move_to(cr, 8, 3); cairo_line_to(cr, 8, 7);
        cairo_move_to(cr, 16, 3); cairo_line_to(cr, 16, 7);
        break;
    case Icon::Globe:
        cairo_arc(cr, 12, 12, 9, 0, 2 * M_PI);
        cairo_move_to(cr, 3, 12); cairo_line_to(cr, 21, 12);
        cairo_move_to(cr, 12, 3); cairo_curve_to(cr, 7, 8, 7, 16, 12, 21);
        cairo_move_to(cr, 12, 3); cairo_curve_to(cr, 17, 8, 17, 16, 12, 21);
        break;
    case Icon::Clock:
        cairo_arc(cr, 12, 12, 9, 0, 2 * M_PI);
        cairo_move_to(cr, 12, 7); cairo_line_to(cr, 12, 12); cairo_line_to(cr, 15.5, 14);
        break;
    case Icon::People:
        cairo_arc(cr, 9, 8, 3.5, 0, 2 * M_PI);
        cairo_move_to(cr, 2.5, 20); cairo_curve_to(cr, 2.5, 14, 15.5, 14, 15.5, 20);
        cairo_new_sub_path(cr); cairo_arc(cr, 16.5, 7.5, 3, -M_PI / 2, M_PI / 2);
        cairo_move_to(cr, 18, 14.2); cairo_curve_to(cr, 20.5, 15, 21.5, 17, 21.5, 20);
        break;
    case Icon::Heart:
    case Icon::HeartFilled:
        cairo_move_to(cr, 12, 20.5);
        cairo_curve_to(cr, 2, 13.5, 2.5, 5, 8, 4.5);
        cairo_curve_to(cr, 10.2, 4.3, 11.4, 5.6, 12, 7);
        cairo_curve_to(cr, 12.6, 5.6, 13.8, 4.3, 16, 4.5);
        cairo_curve_to(cr, 21.5, 5, 22, 13.5, 12, 20.5);
        cairo_close_path(cr);
        if (ic == Icon::HeartFilled) cairo_fill_preserve(cr);
        break;
    case Icon::Trash:
        cairo_move_to(cr, 3.5, 6); cairo_line_to(cr, 20.5, 6);
        cairo_move_to(cr, 9, 6); cairo_line_to(cr, 9, 3); cairo_line_to(cr, 15, 3); cairo_line_to(cr, 15, 6);
        cairo_move_to(cr, 5.5, 6); cairo_line_to(cr, 6.8, 21); cairo_line_to(cr, 17.2, 21); cairo_line_to(cr, 18.5, 6);
        cairo_move_to(cr, 10, 10); cairo_line_to(cr, 10, 17);
        cairo_move_to(cr, 14, 10); cairo_line_to(cr, 14, 17);
        break;
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}
