#include "icons.h"
#include "../../lib/paint.h"

void icon_draw(int x, int y, enum Kind kind, int scale) {
    paint_icon(x, y, file_icons[kind], file_icon_colors, scale);
}
