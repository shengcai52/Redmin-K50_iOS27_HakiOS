/*
 * libhakios-brightness.dylib (iOS 27.2 / Darwin 27 enhanced):
 * 1) BrightnessSystem / BrightnessSystemClient:
 *    - copy CBBrightnessControlAvailable -> kCFBooleanTrue
 *    - copy DisplayBrightness / DisplayInitialBrightness / DisplayBrightnessAuto -> hw.backlight.*
 *    - set DisplayBrightness: 支持 CFNumber 以及 iOS 27.2 CFDictionary (@{"Brightness": ..., "Commit": ...})
 * 2) backboardd 内部 BKDisplayBrightnessController:
 *    - brightnessLevelControlAvailable -> YES
 *    - brightnessLevel / systemDisplayBrightness -> hw.backlight.level / 1000.0f
 *    - setDisplayBrightness:permanently: / setBrightnessLevel:reason:options: -> 同步写入 hw.backlight.level
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

typedef signed char (*set_fn)(id, SEL, id, id);
typedef id (*copy_fn)(id, SEL, id);

enum { CLIENT, SERVER, CLASSES };
static const char *const class_names[CLASSES] = { "BrightnessSystemClient", "BrightnessSystem" };
static set_fn original_set[CLASSES];
static copy_fn original_copy[CLASSES];
static bool trace;
static char process[64] = "?";

static void
say(const char *text)
{
	write(2, text, strlen(text));
}

static bool
read_value(const char *name, int *value)
{
	size_t size = sizeof(*value);

	return sysctlbyname(name, value, &size, NULL, 0) == 0;
}

static bool
write_value(const char *name, int value)
{
	return sysctlbyname(name, NULL, NULL, &value, sizeof(value)) == 0;
}

static void
write_level_double(double number)
{
	if (!(number == number)) {
		return;
	}
	number = number < 0.0 ? 0.0 : number > 1.0 ? 1.0 : number;
	write_value("hw.backlight.level", (int)(number * 1000.0 + 0.5));
}

static bool
read_level_float(float *out)
{
	int automatic = 0, value = 0;

	if (!read_value(read_value("hw.backlight.auto", &automatic) && automatic ? "hw.backlight.shown" : "hw.backlight.level",
	    &value)) {
		return false;
	}
	*out = (float)value / 1000.0f;
	return true;
}

static bool
number_of(CFTypeRef value, double *out)
{
	if (value == NULL) {
		return false;
	}
	if (CFGetTypeID(value) == CFBooleanGetTypeID()) {
		*out = CFBooleanGetValue((CFBooleanRef)value) ? 1.0 : 0.0;
		return true;
	}
	if (CFGetTypeID(value) == CFNumberGetTypeID()) {
		return CFNumberGetValue((CFNumberRef)value, kCFNumberDoubleType, out);
	}
	return false;
}

static bool
brightness_from_value(CFTypeRef value, double *out)
{
	if (number_of(value, out)) {
		return true;
	}
	if (value != NULL && CFGetTypeID(value) == CFDictionaryGetTypeID()) {
		CFDictionaryRef dict = (CFDictionaryRef)value;
		CFTypeRef inner = CFDictionaryGetValue(dict, CFSTR("Brightness"));
		if (inner == NULL) {
			inner = CFDictionaryGetValue(dict, CFSTR("DisplayBrightness"));
		}
		if (inner == NULL) {
			inner = CFDictionaryGetValue(dict, CFSTR("BrightnessLevel"));
		}
		return number_of(inner, out);
	}
	return false;
}

static bool
key_is(CFTypeRef key, CFStringRef name)
{
	return key != NULL && CFGetTypeID(key) == CFStringGetTypeID() && CFEqual(key, name);
}

static void
trace_key(const char *what, int which, CFTypeRef key, CFTypeRef value)
{
	char k[96] = "?", line[256];
	double number = 0;

	if (!trace) {
		return;
	}
	if (key != NULL && CFGetTypeID(key) == CFStringGetTypeID()) {
		CFStringGetCString((CFStringRef)key, k, sizeof(k), kCFStringEncodingUTF8);
	}
	if (number_of(value, &number)) {
		snprintf(line, sizeof(line), "hakios-brightness: %s: %s %s %s = %g\n", process, class_names[which], what, k, number);
	} else if (brightness_from_value(value, &number)) {
		snprintf(line, sizeof(line), "hakios-brightness: %s: %s %s %s (dict Brightness=%g)\n", process, class_names[which], what, k, number);
	} else {
		snprintf(line, sizeof(line), "hakios-brightness: %s: %s %s %s%s\n", process, class_names[which], what, k,
		    value != NULL ? " (not a number)" : "");
	}
	say(line);
}

static void
to_kernel(CFTypeRef key, CFTypeRef value)
{
	double number;

	if (key_is(key, CFSTR("DisplayBrightness"))) {
		if (brightness_from_value(value, &number)) {
			write_level_double(number);
		}
	} else if (key_is(key, CFSTR("DisplayBrightnessAuto"))) {
		if (number_of(value, &number)) {
			write_value("hw.backlight.auto", number != 0.0);
		}
	}
}

static CFTypeRef
from_kernel(CFTypeRef key)
{
	int value;
	float level;

	if (key_is(key, CFSTR("CBBrightnessControlAvailable"))) {
		return CFRetain(kCFBooleanTrue);
	}
	if (key_is(key, CFSTR("DisplayBrightness")) || key_is(key, CFSTR("DisplayInitialBrightness"))) {
		if (!read_level_float(&level)) {
			return NULL;
		}
		return CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &level);
	}
	if (key_is(key, CFSTR("DisplayBrightnessAuto"))) {
		if (!read_value("hw.backlight.auto", &value)) {
			return NULL;
		}
		return CFRetain(value ? kCFBooleanTrue : kCFBooleanFalse);
	}
	return NULL;
}

static signed char
set_property(int which, id self, SEL selector, id value, id key)
{
	trace_key("set", which, (CFTypeRef)key, (CFTypeRef)value);
	to_kernel((CFTypeRef)key, (CFTypeRef)value);
	return original_set[which](self, selector, value, key);
}

static id
copy_property(int which, id self, SEL selector, id key)
{
	CFTypeRef ours = from_kernel((CFTypeRef)key);
	id theirs;

	if (ours != NULL) {
		trace_key("copy (ours)", which, (CFTypeRef)key, ours);
		return (id)ours;
	}
	theirs = original_copy[which](self, selector, key);
	trace_key("copy", which, (CFTypeRef)key, (CFTypeRef)theirs);
	return theirs;
}

static signed char client_set(id s, SEL c, id v, id k) { return set_property(CLIENT, s, c, v, k); }
static signed char server_set(id s, SEL c, id v, id k) { return set_property(SERVER, s, c, v, k); }
static id client_copy(id s, SEL c, id k) { return copy_property(CLIENT, s, c, k); }
static id server_copy(id s, SEL c, id k) { return copy_property(SERVER, s, c, k); }
static const IMP set_imps[CLASSES] = { (IMP)client_set, (IMP)server_set };
static const IMP copy_imps[CLASSES] = { (IMP)client_copy, (IMP)server_copy };

static bool
types_of(Method m, char *out, size_t size)
{
	const char *t = method_getTypeEncoding(m);
	size_t n = 0;

	if (t == NULL) {
		return false;
	}
	for (; *t != '\0' && n + 1 < size; t++) {
		if (*t < '0' || *t > '9') {
			out[n++] = *t;
		}
	}
	out[n] = '\0';
	return true;
}

/* ---- BKDisplayBrightnessController direct hooks (inside backboardd) ---- */

typedef signed char (*bk_avail_fn)(id, SEL);
typedef float (*bk_get_fn)(id, SEL);
typedef void (*bk_set_perm_fn)(id, SEL, float, signed char);
typedef void (*bk_set_reason_id_fn)(id, SEL, float, id, id);
typedef void (*bk_set_reason_i64_fn)(id, SEL, float, long long, id);
typedef void (*bk_set_reason_i32_fn)(id, SEL, float, int, id);

static bk_avail_fn orig_bk_avail;
static bk_get_fn orig_bk_level;
static bk_get_fn orig_bk_sys_level;
static bk_set_perm_fn orig_bk_set_perm;
static bk_set_reason_id_fn orig_bk_set_reason_id;
static bk_set_reason_i64_fn orig_bk_set_reason_i64;
static bk_set_reason_i32_fn orig_bk_set_reason_i32;
static bool bk_looked;

static signed char
hk_bk_avail(id self __attribute__((unused)), SEL cmd __attribute__((unused)))
{
	return 1;
}

static float
hk_bk_level(id self, SEL cmd)
{
	float level = 0.0f;
	if (read_level_float(&level)) {
		return level;
	}
	return orig_bk_level ? orig_bk_level(self, cmd) : 0.5f;
}

static float
hk_bk_sys_level(id self, SEL cmd)
{
	float level = 0.0f;
	if (read_level_float(&level)) {
		return level;
	}
	return orig_bk_sys_level ? orig_bk_sys_level(self, cmd) : 0.5f;
}

static void
hk_bk_set_perm(id self, SEL cmd, float level, signed char perm)
{
	if (trace) {
		char line[160];
		snprintf(line, sizeof(line), "hakios-brightness: %s: BK setDisplayBrightness:%g permanently:%d\n",
		    process, (double)level, (int)perm);
		say(line);
	}
	write_level_double((double)level);
	if (orig_bk_set_perm) {
		orig_bk_set_perm(self, cmd, level, perm);
	}
}

static void
hk_bk_set_reason_id(id self, SEL cmd, float level, id reason, id opts)
{
	if (trace) {
		char line[160];
		snprintf(line, sizeof(line), "hakios-brightness: %s: BK setBrightnessLevel:%g (id)\n",
		    process, (double)level);
		say(line);
	}
	write_level_double((double)level);
	if (orig_bk_set_reason_id) {
		orig_bk_set_reason_id(self, cmd, level, reason, opts);
	}
}

static void
hk_bk_set_reason_i64(id self, SEL cmd, float level, long long reason, id opts)
{
	if (trace) {
		char line[160];
		snprintf(line, sizeof(line), "hakios-brightness: %s: BK setBrightnessLevel:%g (i64=%lld)\n",
		    process, (double)level, reason);
		say(line);
	}
	write_level_double((double)level);
	if (orig_bk_set_reason_i64) {
		orig_bk_set_reason_i64(self, cmd, level, reason, opts);
	}
}

static void
hk_bk_set_reason_i32(id self, SEL cmd, float level, int reason, id opts)
{
	if (trace) {
		char line[160];
		snprintf(line, sizeof(line), "hakios-brightness: %s: BK setBrightnessLevel:%g (i32=%d)\n",
		    process, (double)level, reason);
		say(line);
	}
	write_level_double((double)level);
	if (orig_bk_set_reason_i32) {
		orig_bk_set_reason_i32(self, cmd, level, reason, opts);
	}
}

static void
hook_bk_controller(void)
{
	if (__atomic_load_n(&bk_looked, __ATOMIC_ACQUIRE)) {
		return;
	}
	Class cls = objc_getClass("BKDisplayBrightnessController");
	if (cls == NULL) {
		return;
	}
	__atomic_store_n(&bk_looked, true, __ATOMIC_RELEASE);

	char t_av[32] = "?", t_lv[32] = "?", t_sl[32] = "?", t_sp[32] = "?", t_sr[32] = "?";
	Method m_av = class_getInstanceMethod(cls, sel_registerName("brightnessLevelControlAvailable"));
	Method m_lv = class_getInstanceMethod(cls, sel_registerName("brightnessLevel"));
	Method m_sl = class_getInstanceMethod(cls, sel_registerName("systemDisplayBrightness"));
	Method m_sp = class_getInstanceMethod(cls, sel_registerName("setDisplayBrightness:permanently:"));
	Method m_sr = class_getInstanceMethod(cls, sel_registerName("setBrightnessLevel:reason:options:"));

	if (m_av && types_of(m_av, t_av, sizeof(t_av)) && (strcmp(t_av, "B@:") == 0 || strcmp(t_av, "c@:") == 0)) {
		orig_bk_avail = (bk_avail_fn)method_getImplementation(m_av);
		method_setImplementation(m_av, (IMP)hk_bk_avail);
	}
	if (m_lv && types_of(m_lv, t_lv, sizeof(t_lv)) && strcmp(t_lv, "f@:") == 0) {
		orig_bk_level = (bk_get_fn)method_getImplementation(m_lv);
		method_setImplementation(m_lv, (IMP)hk_bk_level);
	}
	if (m_sl && types_of(m_sl, t_sl, sizeof(t_sl)) && strcmp(t_sl, "f@:") == 0) {
		orig_bk_sys_level = (bk_get_fn)method_getImplementation(m_sl);
		method_setImplementation(m_sl, (IMP)hk_bk_sys_level);
	}
	if (m_sp && types_of(m_sp, t_sp, sizeof(t_sp)) && (strcmp(t_sp, "v@:fB") == 0 || strcmp(t_sp, "v@:fc") == 0)) {
		orig_bk_set_perm = (bk_set_perm_fn)method_getImplementation(m_sp);
		method_setImplementation(m_sp, (IMP)hk_bk_set_perm);
	}
	if (m_sr && types_of(m_sr, t_sr, sizeof(t_sr))) {
		if (strcmp(t_sr, "v@:f@@") == 0) {
			orig_bk_set_reason_id = (bk_set_reason_id_fn)method_getImplementation(m_sr);
			method_setImplementation(m_sr, (IMP)hk_bk_set_reason_id);
		} else if (strcmp(t_sr, "v@:fq@") == 0 || strcmp(t_sr, "v@:fQ@") == 0) {
			orig_bk_set_reason_i64 = (bk_set_reason_i64_fn)method_getImplementation(m_sr);
			method_setImplementation(m_sr, (IMP)hk_bk_set_reason_i64);
		} else if (strcmp(t_sr, "v@:fi@") == 0 || strcmp(t_sr, "v@:fI@") == 0) {
			orig_bk_set_reason_i32 = (bk_set_reason_i32_fn)method_getImplementation(m_sr);
			method_setImplementation(m_sr, (IMP)hk_bk_set_reason_i32);
		}
	}

	char line[256];
	snprintf(line, sizeof(line),
	    "hakios-brightness: %s: BKDisplayBrightnessController av=%s(%s) lv=%s(%s) sl=%s(%s) sp=%s(%s) sr=%s(%s)\n",
	    process,
	    orig_bk_avail ? "ok" : "no", t_av,
	    orig_bk_level ? "ok" : "no", t_lv,
	    orig_bk_sys_level ? "ok" : "no", t_sl,
	    orig_bk_set_perm ? "ok" : "no", t_sp,
	    (orig_bk_set_reason_id || orig_bk_set_reason_i64 || orig_bk_set_reason_i32) ? "ok" : "no", t_sr);
	say(line);
}

static bool looked[CLASSES];

static void
hook(int which)
{
	Class cls = __atomic_load_n(&looked[which], __ATOMIC_ACQUIRE) ? NULL : objc_getClass(class_names[which]);
	Method set = cls ? class_getInstanceMethod(cls, sel_registerName("setProperty:forKey:")) : NULL;
	Method copy = cls ? class_getInstanceMethod(cls, sel_registerName("copyPropertyForKey:")) : NULL;
	char set_types[32] = "?", copy_types[32] = "?", line[256];

	if (cls == NULL) {
		return;
	}
	__atomic_store_n(&looked[which], true, __ATOMIC_RELEASE);
	if (set != NULL && types_of(set, set_types, sizeof(set_types)) &&
	    (strcmp(set_types, "B@:@@") == 0 || strcmp(set_types, "c@:@@") == 0)) {
		original_set[which] = (set_fn)method_getImplementation(set);
		method_setImplementation(set, set_imps[which]);
	}
	if (copy != NULL && types_of(copy, copy_types, sizeof(copy_types)) && strcmp(copy_types, "@@:@") == 0) {
		original_copy[which] = (copy_fn)method_getImplementation(copy);
		method_setImplementation(copy, copy_imps[which]);
	}
	snprintf(line, sizeof(line), "hakios-brightness: %s: %s: setProperty:forKey: %s (%s), copyPropertyForKey: %s (%s)\n",
	    process, class_names[which], original_set[which] ? "ours" : "LEFT ALONE", set_types,
	    original_copy[which] ? "ours" : "LEFT ALONE", copy_types);
	say(line);
}

static bool hook_queued;

static void
hook_late(void *context __attribute__((unused)))
{
	__atomic_store_n(&hook_queued, false, __ATOMIC_SEQ_CST);
	for (int which = 0; which < CLASSES; which++) {
		hook(which);
	}
	hook_bk_controller();
}

static void
image_loaded(const struct mach_header *header __attribute__((unused)))
{
	bool wanted = !__atomic_load_n(&bk_looked, __ATOMIC_ACQUIRE);

	for (int which = 0; which < CLASSES; which++) {
		wanted = wanted || !__atomic_load_n(&looked[which], __ATOMIC_ACQUIRE);
	}
	if (wanted && !__atomic_exchange_n(&hook_queued, true, __ATOMIC_SEQ_CST)) {
		dispatch_async_f(dispatch_get_main_queue(), NULL, hook_late);
	}
}

__attribute__((constructor)) static void
brightness_init(void)
{
	char arguments[1024];
	size_t size = sizeof(arguments);
	int backend_ok;
	char backend[16] = "?";
	size_t backend_size = sizeof(backend);

	if (sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) == 0) {
		arguments[sizeof(arguments) - 1] = '\0';
		trace = strstr(arguments, "bl_trace=1") != NULL;
	}
	{
		const char *name = getprogname();

		if (name != NULL) {
			strlcpy(process, name, sizeof(process));
		}
	}
	backend_ok = sysctlbyname("hw.backlight.backend", backend, &backend_size, NULL, 0) == 0;
	if (!backend_ok || strcmp(backend, "none") == 0) {
		char line[160];

		snprintf(line, sizeof(line), "hakios-brightness: %s: the kernel has no backlight (%s): CoreBrightness left alone\n",
		    process, backend_ok ? backend : "no hw.backlight");
		say(line);
		return;
	}
	for (int which = 0; which < CLASSES; which++) {
		hook(which);
	}
	hook_bk_controller();
	objc_addLoadImageFunc(image_loaded);
}
