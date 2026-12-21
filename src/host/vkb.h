/* On-screen keyboard layout shared by the input code (main.cpp) and the
   renderer (render.cpp). Coordinates use a 10-column grid; row is 0..3
   (top to bottom) and w is the key width in columns. */
#ifndef RPGMAKERXP_VKB_H
#define RPGMAKERXP_VKB_H

enum {
    VKB_ACT_LETTER = 0, /* letter key; ch is the lowercase letter */
    VKB_ACT_CHAR,       /* fixed character; label is drawn, ch is sent */
    VKB_ACT_SHIFT,
    VKB_ACT_PAGE,
    VKB_ACT_DEL,
    VKB_ACT_OK,
    VKB_ACT_ESC
};

struct VkbKey {
    const char* label;  /* drawing label; unused for VKB_ACT_LETTER */
    float x;            /* left edge in columns (0..10) */
    int row;            /* 0..3 */
    float w;            /* width in columns */
    unsigned char action;
    unsigned char ch;   /* character sent for LETTER and CHAR keys */
    unsigned char retrok; /* RETROK_* value sent for key-state edges */
};

#define VKB_LETTER(x, row, w, c, rk) \
    { 0, (x), (row), (w), VKB_ACT_LETTER, (unsigned char)(c), (unsigned char)(rk) }
#define VKB_CHAR(x, row, w, lbl, c, rk) \
    { (lbl), (x), (row), (w), VKB_ACT_CHAR, (unsigned char)(c), (unsigned char)(rk) }
#define VKB_CTRL(x, row, w, lbl, act) \
    { (lbl), (x), (row), (w), (act), 0, 0 }

static const struct VkbKey g_vkb_letters[] = {
    /* row 0 */
    VKB_LETTER(0.0f, 0, 1.0f, 'q', 113), VKB_LETTER(1.0f, 0, 1.0f, 'w', 119),
    VKB_LETTER(2.0f, 0, 1.0f, 'e', 101), VKB_LETTER(3.0f, 0, 1.0f, 'r', 114),
    VKB_LETTER(4.0f, 0, 1.0f, 't', 116), VKB_LETTER(5.0f, 0, 1.0f, 'y', 121),
    VKB_LETTER(6.0f, 0, 1.0f, 'u', 117), VKB_LETTER(7.0f, 0, 1.0f, 'i', 105),
    VKB_LETTER(8.0f, 0, 1.0f, 'o', 111), VKB_LETTER(9.0f, 0, 1.0f, 'p', 112),
    /* row 1 */
    VKB_LETTER(0.5f, 1, 1.0f, 'a', 97), VKB_LETTER(1.5f, 1, 1.0f, 's', 115),
    VKB_LETTER(2.5f, 1, 1.0f, 'd', 100), VKB_LETTER(3.5f, 1, 1.0f, 'f', 102),
    VKB_LETTER(4.5f, 1, 1.0f, 'g', 103), VKB_LETTER(5.5f, 1, 1.0f, 'h', 104),
    VKB_LETTER(6.5f, 1, 1.0f, 'j', 106), VKB_LETTER(7.5f, 1, 1.0f, 'k', 107),
    VKB_LETTER(8.5f, 1, 1.0f, 'l', 108),
    /* row 2 */
    VKB_CTRL(0.0f, 2, 2.0f, "SHIFT", VKB_ACT_SHIFT),
    VKB_LETTER(2.0f, 2, 1.0f, 'z', 122), VKB_LETTER(3.0f, 2, 1.0f, 'x', 120),
    VKB_LETTER(4.0f, 2, 1.0f, 'c', 99), VKB_LETTER(5.0f, 2, 1.0f, 'v', 118),
    VKB_LETTER(6.0f, 2, 1.0f, 'b', 98), VKB_LETTER(7.0f, 2, 1.0f, 'n', 110),
    VKB_LETTER(8.0f, 2, 1.0f, 'm', 109),
    VKB_CHAR(9.0f, 2, 1.0f, ".", '.', 46),
    /* row 3 */
    VKB_CTRL(0.0f, 3, 1.5f, "123", VKB_ACT_PAGE),
    VKB_CHAR(1.5f, 3, 4.0f, "SPACE", ' ', 32),
    VKB_CTRL(5.5f, 3, 1.5f, "DEL", VKB_ACT_DEL),
    VKB_CTRL(7.0f, 3, 1.5f, "OK", VKB_ACT_OK),
    VKB_CTRL(8.5f, 3, 1.5f, "ESC", VKB_ACT_ESC)
};

static const struct VkbKey g_vkb_symbols[] = {
    /* row 0 */
    VKB_CHAR(0.0f, 0, 1.0f, "1", '1', 49), VKB_CHAR(1.0f, 0, 1.0f, "2", '2', 50),
    VKB_CHAR(2.0f, 0, 1.0f, "3", '3', 51), VKB_CHAR(3.0f, 0, 1.0f, "4", '4', 52),
    VKB_CHAR(4.0f, 0, 1.0f, "5", '5', 53), VKB_CHAR(5.0f, 0, 1.0f, "6", '6', 54),
    VKB_CHAR(6.0f, 0, 1.0f, "7", '7', 55), VKB_CHAR(7.0f, 0, 1.0f, "8", '8', 56),
    VKB_CHAR(8.0f, 0, 1.0f, "9", '9', 57), VKB_CHAR(9.0f, 0, 1.0f, "0", '0', 48),
    /* row 1 */
    VKB_CHAR(0.0f, 1, 1.0f, "-", '-', 45), VKB_CHAR(1.0f, 1, 1.0f, "_", '_', 45),
    VKB_CHAR(2.0f, 1, 1.0f, "=", '=', 61), VKB_CHAR(3.0f, 1, 1.0f, "+", '+', 61),
    VKB_CHAR(4.0f, 1, 1.0f, "!", '!', 49), VKB_CHAR(5.0f, 1, 1.0f, "?", '?', 47),
    VKB_CHAR(6.0f, 1, 1.0f, ".", '.', 46), VKB_CHAR(7.0f, 1, 1.0f, ",", ',', 44),
    VKB_CHAR(8.0f, 1, 1.0f, ":", ':', 59), VKB_CHAR(9.0f, 1, 1.0f, ";", ';', 59),
    /* row 2 */
    VKB_CHAR(0.0f, 2, 1.0f, "@", '@', 50), VKB_CHAR(1.0f, 2, 1.0f, "#", '#', 51),
    VKB_CHAR(2.0f, 2, 1.0f, "$", '$', 52), VKB_CHAR(3.0f, 2, 1.0f, "%", '%', 53),
    VKB_CHAR(4.0f, 2, 1.0f, "&", '&', 55), VKB_CHAR(5.0f, 2, 1.0f, "*", '*', 56),
    VKB_CHAR(6.0f, 2, 1.0f, "(", '(', 57), VKB_CHAR(7.0f, 2, 1.0f, ")", ')', 48),
    VKB_CHAR(8.0f, 2, 1.0f, "/", '/', 47), VKB_CHAR(9.0f, 2, 1.0f, "\\", '\\', 92),
    /* row 3 */
    VKB_CTRL(0.0f, 3, 1.5f, "ABC", VKB_ACT_PAGE),
    VKB_CHAR(1.5f, 3, 4.0f, "SPACE", ' ', 32),
    VKB_CTRL(5.5f, 3, 1.5f, "DEL", VKB_ACT_DEL),
    VKB_CTRL(7.0f, 3, 1.5f, "OK", VKB_ACT_OK),
    VKB_CTRL(8.5f, 3, 1.5f, "ESC", VKB_ACT_ESC)
};

#undef VKB_LETTER
#undef VKB_CHAR
#undef VKB_CTRL

#endif
