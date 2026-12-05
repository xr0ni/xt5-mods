/* XPP menu layout stub for xt5-431: compile-time placeholders only.
 * The XPP menu entry engine is not active on this target (no layout data
 * from xpp-layout); these values satisfy the static assertions in
 * menu_entries.c and size the arrays at their minimum. Replace with real
 * values once the xt5-431 menu layout is reverse-engineered. */
#ifndef XPP_MENU_HEADER_H
#define XPP_MENU_HEADER_H

/* Row terminator. */
#define XPP_MENU_ROW_END 0xffffu

/* Text resource tagging (placeholder). */
#define XPP_TEXT_TAG       0xfc000000u
#define XPP_TEXT_TAG_MASK  0xff000000u
#define XPP_DECLARED_TEXT_BIAS 0u

/* OSD object type bytes at +0xc (placeholder). */
#define XPP_OBJECT_MESSAGE 0x01u
#define XPP_OBJECT_TEXT    0x02u
#define XPP_OBJECT_ICON    0x04u

/* Declaration bounds: minimum sizes to satisfy static assertions. */
#define XPP_MENU_BOUND_ENTRIES 8
#define XPP_MENU_BOUND_VALUES  32

/* Stock menu table header — layout modeled on xt20-211. */
struct menu_table {
    unsigned short index;
    unsigned short property;
    unsigned int rows_per_page;
    unsigned int zero;
    unsigned int parent;
    const struct menu_row *rows;
    const struct menu_resource *resources;
    unsigned int id;
};
#define XPP_MENU_TABLE(index_, property_, rows_per_page_, parent_, rows_, resources_, id_, kind_, flags_) \
    ((struct menu_table){ index_, property_, rows_per_page_, 0, parent_, rows_, resources_, id_ })
#define XPP_MENU_ROWS_OFFSET __builtin_offsetof(struct menu_table, rows)
#define XPP_MENU_RESOURCES_OFFSET __builtin_offsetof(struct menu_table, resources)

/* Table header identity. */
struct xpp_menu_head { unsigned int index; };
#define XPP_HEAD_KIND(head_)  0u
#define XPP_HEAD_FLAGS(head_) 0u

/* Chooser table header (Fn button strip). */
#define XPP_CHOOSER_INDEX          0u
#define XPP_CHOOSER_ID             0u
#define XPP_CHOOSER_KIND           0u
#define XPP_CHOOSER_FLAGS          0u
#define XPP_CHOOSER_ROWS_PER_PAGE  8u
#define XPP_CHOOSER_HEAD { 0u }

/* Quick menu table header. */
#define XPP_QUICK_INDEX            0u
#define XPP_QUICK_KIND             0u
#define XPP_QUICK_FLAGS            0u
#define XPP_QUICK_ROWS_PER_PAGE    8u
#define XPP_QUICK_HEAD { 0u }

/* SET-UP option / image option heads. */
#define XPP_SETUP_OPTION_HEAD { 0u }
#define XPP_IMAGE_OPTION_HEAD { 0u }

/* Page (list popup) table header. */
#define XPP_PAGE_INDEX             0u
#define XPP_PAGE_KEY               0u
#define XPP_PAGE_KIND              0u
#define XPP_PAGE_FLAGS             0u
#define XPP_PAGE_HEAD { 0u }

/* Rows per page in list popups. */
#define XPP_LIST_ROWS_PER_PAGE     7u

/* Menu item property. */
#define XPP_MENUCOM_PROPERTY       0x7f01u
#define XPP_PIXEL_CHOOSER_KEY      0u

/* Stock row counts: one dummy row per list (zero would leave a bare comma
 * in the initializer). The engine is inert so the values are unused. */
#define XPP_STOCK_FUNC_ROWS        1
#define XPP_STOCK_QUICK_ROWS       1
#define XPP_STOCK_SELECTABLE_ROWS  1
#define XPP_STOCK_SETUP_SAVE_ROWS  1
#define XPP_STOCK_IMAGE_ROWS       1
#define XPP_STOCK_SETUP_ROOT_ROWS  1

/* Stock row list initializers: one dummy row per list. */
#define XPP_STOCK_FUNC_ROW_LIST        {0xfffe, 0}
#define XPP_STOCK_QUICK_ROW_LIST       {0xfffe, 0}
#define XPP_STOCK_SELECTABLE_ROW_LIST  {0xfffe, 0}
#define XPP_STOCK_SETUP_SAVE_ROW_LIST  {0xfffe, 0}
#define XPP_STOCK_IMAGE_ROW_LIST       {0xfffe, 0}
#define XPP_STOCK_SETUP_ROOT_ROW_LIST  {0xfffe, 0}

/* Fn/Q assignment icons (stock IMAGE SIZE row's icon). */
#define XPP_FN_ENTRY_ICON    0xff000400u
#define XPP_QUICK_ENTRY_ICON 0xff000400u

/* Fn/Q properties and row counts. */
#define XPP_FN_PROPERTY      0u
#define XPP_FN_PROPERTIES    1u
#define XPP_Q_PROPERTY       0u
#define XPP_Q_PROPERTIES     1u

/* UI info pointers (Fn index byte, Q slot byte) — placeholder dummy. */
static unsigned char xpp_stub_fn_index_, xpp_stub_quick_slot_;
#define XPP_UI_INFO_FN_INDEX    ((volatile unsigned char *)&xpp_stub_fn_index_)
#define XPP_UI_INFO_QUICK_SLOT  ((volatile unsigned char *)&xpp_stub_quick_slot_)

/* Menu table hook firmware symbols not yet located on this target. */
#define XPP_MENU_TABLE_HOOKS_DISABLED 1

#endif /* XPP_MENU_HEADER_H */
