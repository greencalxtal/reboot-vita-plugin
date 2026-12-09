/*
 * Adds "Restart" to the menu shown when the power button is held.
 *
 * The RCO is not modified: the plugin opens the menu's own template a second
 * time, turns its grey button into Restart and hides the other one. Cancel stays
 * on the left; Power Off and Restart form a centred column on the right.
 * Addresses and ABI: docs/FINDINGS.md.
 */
#include <stddef.h>
#include <stdint.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/registrymgr.h>
#include <taihen.h>

/* SceShell 3.65 retail */
#define SHELL_NID             0x5549BF1F
#define OFF_DIALOG_OPEN       0x236CA0 /* seg0: builds the dialog */
#define OFF_DIALOG_FADE_IN    0x237ACE /* seg0: fades the buttons in */
#define OFF_BACK_HANDLER      0x237DD4 /* seg0: cancel through the back handler */
#define OFF_BACK_UNREGISTER   0x2353F2 /* seg0 */
#define OFF_REQUEST_RESET     0x24A7D8 /* seg0: queues the cold reset */
#define OFF_HANDLER_VTABLE    0x52E744 /* seg0: vtable of an event handler */
#define OFF_POWER_PLUGIN      0x068F68 /* seg1: power_manage_plugin plugin */

/* IDs from power_manage_plugin.rco */
#define ID_DIALOG_TEMPLATE    0xA50912E8
#define ID_BOX                0x22BCFCA7
#define ID_GREY_BUTTON        0xDAA3B740
#define ID_POWEROFF_BUTTON    0xDC1CF502

/* ScePaf widgets */
#define WIDGET_ID             0x14C
#define WIDGET_SHOW_STATE     0x184
#define WIDGET_FLAGS          0x196
#define WIDGET_VISIBLE        0x80
#define WIDGET_VT_APPLY_SHOW  0x94
#define WIDGET_VT_SET_LABEL   0x11C
#define EVENT_CLICK           0x10000008
#define POSITION_FLAGS        0x10000

/* Button height (92) plus the template spacing (40) */
#define ROW_STEP              132.0f
/* The template puts the grey button at x=-190 and Power Off at x=+190 */
#define COLUMN_DISTANCE       380.0f

typedef struct Widget Widget;

typedef struct {
	const char *data;
	uint32_t length;
	uint32_t unused;
	uint32_t id;
} Element;

typedef struct {
	uint16_t *data;
	uint32_t length;
} WString;

/* SceShell's dialog object */
typedef struct {
	Widget *root;
	Widget *poweroff;
	Widget *cancel;
	Widget *standby; /* PS TV only; unused on Vita */
	Widget *back;
	Widget *help;
} Dialog;

typedef struct {
	const void *vtable;
	uint8_t flags;
	void *userdata;
	void (*callback)(void);
} EventHandler;

static void *(*paf_malloc)(uint32_t size);
static void (*paf_free)(void *ptr);
static Widget *(*paf_find_child)(Widget *parent, const Element *element, int flags);
static void *(*paf_template_param_init)(void *param);
static int (*paf_template_open)(void *plugin, Widget *parent, const Element *element, void *param);
static int (*paf_register_event)(Widget *widget, int event, EventHandler *handler, int flags);
static int (*paf_set_visibility_anim)(float delay, Widget *widget, void *anim, int mode, int flags);
static int (*paf_set_position)(float delay, Widget *widget, const float *position,
                               void *anim, int flags, int a, int b, int c);

static void (*shell_back_unregister)(void *handler, int arg);
static int (*shell_request_cold_reset)(void *client, int arg);

static uintptr_t shell_seg0, shell_seg1;

static SceUID hook_ids[2] = {-1, -1};
static tai_hook_ref_t open_ref, fade_ref;

/* Widgets of the open dialog, to reposition them after the fade */
static Widget *reboot_button;
static Widget *main_box, *reboot_box;

static const uint16_t *const restart_labels[] = {
	u"再起動",        u"Restart",          u"Redémarrer",     u"Reiniciar",
	u"Neu starten",   u"Riavvia",          u"Opnieuw starten", u"Reiniciar",
	u"Перезагрузить", u"다시 시작",        u"重新啟動",       u"重新启动",
	u"Käynnistä uudelleen", u"Starta om",  u"Genstart",       u"Start på nytt",
	u"Uruchom ponownie",    u"Reiniciar",  u"Restart",        u"Yeniden başlat",
};

#define LOG_DIR  "ux0:data/reboot-menu"

#ifdef REBOOT_MENU_DEBUG
#define LOG_PATH LOG_DIR "/log.txt"

static void log_line(const char *text)
{
	SceUID fd = sceIoOpen(LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);

	if (fd >= 0) {
		sceIoWrite(fd, text, sceClibStrnlen(text, 256));
		sceIoClose(fd);
	}
}

#define LOG(...)                                           \
	do {                                               \
		char line_[256];                           \
		sceClibSnprintf(line_, sizeof(line_), __VA_ARGS__); \
		log_line(line_);                           \
	} while (0)
#else
#define LOG(...) do { } while (0)
#endif

static uint32_t widget_id(const Widget *widget)
{
	return *(const uint32_t *)((const char *)widget + WIDGET_ID);
}

static void widget_set_id(Widget *widget, uint32_t id)
{
	*(uint32_t *)((char *)widget + WIDGET_ID) = id;
}

static void *widget_method(const Widget *widget, int offset)
{
	const char *vtable = *(const char *const *)widget;

	return *(void *const *)(vtable + offset);
}

static Widget *find_child(Widget *parent, uint32_t id)
{
	Element element = {"", 0, 0, id};

	return paf_find_child(parent, &element, 0);
}

static void move_widget(Widget *widget, float x, float y)
{
	float position[4] = {x, y, 0.0f, 0.0f};

	paf_set_position(0.0f, widget, position, NULL, POSITION_FLAGS, 0, 0, 0);
}

/* The same sequence SceShell uses to hide its buttons before the fade */
static void hide_widget(Widget *widget)
{
	void (*apply_show)(float, Widget *, int) = widget_method(widget, WIDGET_VT_APPLY_SHOW);

	*((uint8_t *)widget + WIDGET_FLAGS) &= (uint8_t)~WIDGET_VISIBLE;
	*((uint8_t *)widget + WIDGET_SHOW_STATE) = 0xFF;
	apply_show(0.0f, widget, 1);
	paf_set_visibility_anim(0.0f, widget, NULL, 2, 0);
}

static const uint16_t *restart_label(void)
{
	int language = 1;

	if (sceRegMgrGetKeyInt("/CONFIG/SYSTEM", "language", &language) < 0 || language < 0 ||
	    language >= (int)(sizeof(restart_labels) / sizeof(restart_labels[0]))) {
		language = 1;
	}

	return restart_labels[language];
}

/* With "indent" leading spaces, the text (centred in the button) moves right by
 * half their width */
static int set_label(Widget *widget, const uint16_t *text, uint32_t indent)
{
	int (*method)(Widget *, WString *) = widget_method(widget, WIDGET_VT_SET_LABEL);
	uint32_t length = 0;

	while (text[length]) {
		length++;
	}

	uint16_t *copy = paf_malloc((indent + length + 1) * sizeof(*copy));

	if (!copy) {
		return -1;
	}
	for (uint32_t i = 0; i < indent; i++) {
		copy[i] = ' ';
	}
	sceClibMemcpy(copy + indent, text, (length + 1) * sizeof(*copy));

	WString string = {copy, indent + length};

	method(widget, &string);
	/* The method may swap the buffer: free whichever one is left */
	paf_free(string.data);
	return 0;
}

static void on_reboot_clicked(void)
{
	LOG("restart pressed\n");
	/* Same as Power Off: remove the back handler first so it cannot be cancelled */
	shell_back_unregister((void *)(shell_seg0 + OFF_BACK_HANDLER + 1), 0);

	int result = shell_request_cold_reset(NULL, 0);

	LOG("reset request: 0x%08X\n", result);
	(void)result;
}

static int register_click(Widget *widget, void (*callback)(void))
{
	EventHandler *handler = paf_malloc(sizeof(*handler));

	if (!handler) {
		return -1;
	}

	handler->vtable = (const void *)(shell_seg0 + OFF_HANDLER_VTABLE);
	handler->flags = 2; /* the widget owns it and frees it */
	handler->userdata = NULL;
	handler->callback = callback;

	return paf_register_event(widget, EVENT_CLICK, handler, 0);
}

/*
 * Each box's layout decides the x of its buttons and centres the group
 * vertically. Raising Power Off by half a row moves Cancel down a quarter and
 * Power Off up another, so the box is raised by that quarter. The copied box is
 * moved as a whole, without touching its button.
 */
static void arrange(const Dialog *dialog)
{
	move_widget(dialog->poweroff, 0.0f, ROW_STEP / 2);
	move_widget(main_box, 0.0f, ROW_STEP / 4);
	move_widget(reboot_box, COLUMN_DISTANCE, -ROW_STEP / 2);
}

static int resolve(const char *module, uint32_t nid, void *target)
{
	return taiGetModuleExportFunc(module, TAI_ANY_LIBRARY, nid, (uintptr_t *)target);
}

/* ScePaf may not be loaded when the plugin starts: resolve when the menu opens */
static int resolve_paf(void)
{
	static int resolved;
	int ok = 1;

	if (resolved) {
		return 0;
	}

	ok &= resolve("ScePaf", 0xFC5CD359, &paf_malloc) >= 0;
	ok &= resolve("ScePaf", 0x1B77082E, &paf_free) >= 0;
	ok &= resolve("ScePaf", 0x9D304F4A, &paf_find_child) >= 0;
	ok &= resolve("ScePaf", 0x99300D8B, &paf_template_param_init) >= 0;
	ok &= resolve("ScePaf", 0xAB0DB9B0, &paf_template_open) >= 0;
	ok &= resolve("ScePaf", 0xFB7FE189, &paf_register_event) >= 0;
	ok &= resolve("ScePaf", 0x4588699E, &paf_set_visibility_anim) >= 0;
	ok &= resolve("ScePaf", 0xE29AB31F, &paf_set_position) >= 0;

	resolved = ok;
	return ok ? 0 : -1;
}

/*
 * Icon next to "Restart". Follows the sequence SceShell uses to load a loose
 * PNG and put it on a widget. It is optional: without the PNG, or if an earlier
 * attempt never finished, the button only shows its text.
 */
#define OFF_TEXTURE_LOADER    0x0123B0 /* seg1: image loader */
#define LOADER_VT_LOAD        0x08
#define SURFACE_VT_RELEASE    0x1C
#define WIDGET_VT_SET_TEXTURE 0x110
/* Template of the battery icons: a box with four 120x60 planes, each holding a
 * 36x36 one (the PNG is 120x60) */
#define ID_ICON_TEMPLATE      0x4852BD17
#define ID_ICON_BOX           0x6B835E44
#define ID_ICON_PLANE         0xC822ACF8
/* The first plane sits at x=-195 inside the box. Icon and text form a group
 * centred in the button: ICON_SIZE + ICON_GAP wide plus the text. The text is
 * always (ICON_SIZE + ICON_GAP) / 2 right of the centre, and the icon sits left
 * of the text, whose width depends on the language (it is estimated) */
#define ICON_FIRST_X          (-195.0f)
#define ICON_SIZE             36.0f
#define ICON_GAP              16.0f
#define TEXT_SHIFT            ((ICON_SIZE + ICON_GAP) / 2)
#define SPACE_WIDTH           10.4f /* width of a space, measured on screen */
#define GLYPH_WIDTH           13.5f /* average Latin glyph of the system font */
#define ICON_PATH             LOG_DIR "/restart-icon.png"
/* Exists while the icon is being set up: if it is still there later, the last
 * attempt did not finish (SceShell crashed) and it is not retried */
#define ICON_PENDING_PATH     LOG_DIR "/icon-pending"

typedef struct {
	const char *data;
	uint32_t length;
} String;

static float estimate_width(const uint16_t *text)
{
	float width = 0.0f;

	for (; *text; text++) {
		width += *text >= 0x2E80 ? 2 * GLYPH_WIDTH : GLYPH_WIDTH;
	}
	return width;
}

static void place_icon(void *plugin, Widget *button)
{
	static const uint32_t outer_ids[4] = {0xEBB268FE, 0x63B57E88, 0xB7BC48F4, 0xE455CE89};
	void **holder = *(void ***)(shell_seg1 + OFF_TEXTURE_LOADER);

	if (!holder || !*holder) {
		LOG("icon: no loader\n");
		return;
	}

	Element element = {"", 0, 0, ID_ICON_TEMPLATE};
	uint32_t param[8];

	sceClibMemset(param, 0, sizeof(param));
	LOG("icon: open template\n");
	paf_template_open(plugin, button, &element, paf_template_param_init(param));

	Widget *box = find_child(button, ID_ICON_BOX);

	if (!box) {
		LOG("icon: no box\n");
		return;
	}

	Widget *outer = find_child(box, outer_ids[0]);
	Widget *inner = outer ? find_child(outer, ID_ICON_PLANE) : NULL;

	for (int i = 1; i < 4; i++) {
		Widget *unused = find_child(box, outer_ids[i]);

		if (unused) {
			hide_widget(unused);
		}
	}
	if (!outer || !inner) {
		LOG("icon: no plane\n");
		hide_widget(box);
		return;
	}

	void *loader = *holder;
	int (*load)(void *, String *, void **, void *, int, int) =
		widget_method(loader, LOADER_VT_LOAD);
	String path = {ICON_PATH, sizeof(ICON_PATH) - 1};
	void *surface = NULL;

	LOG("icon: load\n");
	load(loader, &path, &surface, NULL, 0, 0);
	if (!surface) {
		LOG("icon: load failed\n");
		hide_widget(box);
		return;
	}

	/* The outer plane draws its own background (a bordered rectangle): give it
	 * the image, which already has its size, and hide the inner one */
	void (*set_texture)(Widget *, void **, int, int) =
		widget_method(outer, WIDGET_VT_SET_TEXTURE);

	hide_widget(inner);

	LOG("icon: assign\n");
	set_texture(outer, &surface, 0, 0);
	if (surface) {
		void (*release)(void *) = widget_method(surface, SURFACE_VT_RELEASE);

		release(surface);
	}

	/* Icon centre relative to the button's: group = icon + gap + text */
	float icon_centre = -(ICON_GAP + estimate_width(restart_label())) / 2;
	uint32_t indent = (uint32_t)(2 * TEXT_SHIFT / SPACE_WIDTH + 0.5f);

	set_label(button, restart_label(), indent);
	move_widget(box, icon_centre - ICON_FIRST_X, 0.0f);
	LOG("icon: done\n");
}

static void add_icon(void *plugin, Widget *button)
{
	SceIoStat stat;

	/* Without an image there is nothing to do; with a leftover mark, do not retry */
	if (sceIoGetstat(ICON_PATH, &stat) < 0 || sceIoGetstat(ICON_PENDING_PATH, &stat) >= 0) {
		return;
	}

	SceUID mark = sceIoOpen(ICON_PENDING_PATH, SCE_O_WRONLY | SCE_O_CREAT, 0666);

	/* If the mark cannot be written, do not risk it */
	if (mark < 0) {
		return;
	}
	sceIoClose(mark);
	place_icon(plugin, button);
	sceIoRemove(ICON_PENDING_PATH);
}

static void add_reboot_button(Dialog *dialog)
{
	/* A "Standby" button means this is the PS TV menu: leave it alone */
	if (!dialog->root || !dialog->poweroff || !dialog->cancel || dialog->standby) {
		return;
	}

	if (resolve_paf() < 0) {
		LOG("ScePaf: missing functions\n");
		return;
	}

	Widget *box = find_child(dialog->root, ID_BOX);
	void *plugin = *(void **)(shell_seg1 + OFF_POWER_PLUGIN);

	if (!box || !plugin || widget_id(box) != ID_BOX) {
		LOG("no box or no plugin: %p %p\n", box, plugin);
		return;
	}

	Element element = {"", 0, 0, ID_DIALOG_TEMPLATE};
	uint32_t param[8];

	sceClibMemset(param, 0, sizeof(param));

	/* The copy has the same IDs: hide the original's meanwhile */
	widget_set_id(box, 0);
	paf_template_open(plugin, dialog->root, &element, paf_template_param_init(param));
	Widget *copy = find_child(dialog->root, ID_BOX);
	widget_set_id(box, ID_BOX);

	if (!copy || copy == box) {
		LOG("could not copy the template\n");
		return;
	}

	Widget *button = find_child(copy, ID_GREY_BUTTON);
	Widget *spare = find_child(copy, ID_POWEROFF_BUTTON);

	if (spare) {
		hide_widget(spare);
	}
	if (!button || !spare) {
		LOG("incomplete copy: %p %p\n", button, spare);
		if (button) {
			hide_widget(button);
		}
		return;
	}

	/* Hidden like the others: SceShell's fade shows it */
	hide_widget(button);

	/* Without a new label it would still say Cancel and reboot when pressed */
	if (set_label(button, restart_label(), 0) < 0 ||
	    register_click(button, on_reboot_clicked) < 0) {
		LOG("could not set up the button\n");
		return;
	}

	add_icon(plugin, button);

	reboot_button = button;
	main_box = box;
	reboot_box = copy;
	/* The "Standby" slot is free on Vita: using it makes SceShell's fade and
	 * close treat the new button like the others */
	dialog->standby = button;
	arrange(dialog);
}

static void dialog_open_hook(Dialog *dialog)
{
	int was_closed = !dialog->root;

	TAI_CONTINUE(void, open_ref, dialog);

	if (was_closed) {
		reboot_button = NULL;
		add_reboot_button(dialog);
	}
}

static void dialog_fade_in_hook(Dialog *dialog)
{
	TAI_CONTINUE(void, fade_ref, dialog);

	if (reboot_button && dialog->standby == reboot_button) {
		arrange(dialog);
	}
}

/*
 * Checks the start of each function before hooking or calling it. The loader
 * rewrites absolute constants (movw/movt) when it loads SceShell, so those bits
 * are not compared: each halfword has a mask.
 */
typedef struct {
	uint16_t value;
	uint16_t mask;
} HalfwordPattern;

#define MOVW_MASK 0xFBF0 /* high bits of movw/movt (i, imm4 excluded) */
#define MOVW_RD   0x8F00 /* rd of movw/movt (imm3 and imm8 excluded) */

static int code_matches(uint32_t offset, const HalfwordPattern *pattern, int count)
{
	const uint16_t *code = (const uint16_t *)(shell_seg0 + offset);

	for (int i = 0; i < count; i++) {
		if ((code[i] & pattern[i].mask) != (pattern[i].value & pattern[i].mask)) {
			return 0;
		}
	}
	return 1;
}

static int shell_is_supported(void)
{
	static const HalfwordPattern open_code[] = {
		{0xE92D, 0xFFFF}, {0x43F0, 0xFFFF}, {0xED2D, 0xFFFF}, {0x8A02, 0xFFFF}};
	static const HalfwordPattern fade_code[] = {
		{0xE92D, 0xFFFF}, {0x41F0, 0xFFFF}, {0xB098, 0xFFFF}, {0xF647, MOVW_MASK}};
	static const HalfwordPattern back_code[] = {
		{0xB510, 0xFFFF}, {0xF64B, MOVW_MASK}, {0x7340, MOVW_RD}, {0xF2C8, MOVW_MASK}};
	static const HalfwordPattern reset_code[] = {
		{0xE92D, 0xFFFF}, {0x43F0, 0xFFFF}, {0xB083, 0xFFFF}, {0xF647, MOVW_MASK}};

	return code_matches(OFF_DIALOG_OPEN, open_code, 4) &&
	       code_matches(OFF_DIALOG_FADE_IN, fade_code, 4) &&
	       code_matches(OFF_BACK_UNREGISTER, back_code, 4) &&
	       code_matches(OFF_REQUEST_RESET, reset_code, 4);
}

static void release_hooks(void)
{
	if (hook_ids[1] >= 0) {
		taiHookRelease(hook_ids[1], fade_ref);
		hook_ids[1] = -1;
	}
	if (hook_ids[0] >= 0) {
		taiHookRelease(hook_ids[0], open_ref);
		hook_ids[0] = -1;
	}
}

void _start() __attribute__((weak, alias("module_start")));

int module_start(SceSize args, const void *argp)
{
	(void)args;
	(void)argp;

#ifdef REBOOT_MENU_DEBUG
	sceIoMkdir(LOG_DIR, 0777);
	sceIoRemove(LOG_PATH);
#endif

	tai_module_info_t tai_info;

	tai_info.size = sizeof(tai_info);
	if (taiGetModuleInfo("SceShell", &tai_info) < 0 || tai_info.module_nid != SHELL_NID) {
		LOG("unsupported SceShell\n");
		return SCE_KERNEL_START_NO_RESIDENT;
	}

	SceKernelModuleInfo info;

	sceClibMemset(&info, 0, sizeof(info));
	info.size = sizeof(info);
	if (sceKernelGetModuleInfo(tai_info.modid, &info) < 0) {
		return SCE_KERNEL_START_NO_RESIDENT;
	}
	shell_seg0 = (uintptr_t)info.segments[0].vaddr;
	shell_seg1 = (uintptr_t)info.segments[1].vaddr;

	if (!shell_is_supported()) {
		LOG("unexpected code: seg0=%08x seg1=%08x\n", (unsigned)shell_seg0,
		    (unsigned)shell_seg1);
		return SCE_KERNEL_START_NO_RESIDENT;
	}

	shell_back_unregister = (void *)(shell_seg0 + OFF_BACK_UNREGISTER + 1);
	shell_request_cold_reset = (void *)(shell_seg0 + OFF_REQUEST_RESET + 1);

	hook_ids[0] = taiHookFunctionOffset(&open_ref, tai_info.modid, 0, OFF_DIALOG_OPEN, 1,
	                                    dialog_open_hook);
	hook_ids[1] = taiHookFunctionOffset(&fade_ref, tai_info.modid, 0, OFF_DIALOG_FADE_IN, 1,
	                                    dialog_fade_in_hook);
	if (hook_ids[0] < 0 || hook_ids[1] < 0) {
		LOG("hooks: 0x%08X 0x%08X\n", hook_ids[0], hook_ids[1]);
		release_hooks();
		return SCE_KERNEL_START_NO_RESIDENT;
	}

	LOG("loaded\n");
	return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize args, const void *argp)
{
	(void)args;
	(void)argp;

	release_hooks();
	return SCE_KERNEL_STOP_SUCCESS;
}
