/* PDF operators for Petersburg's retained vector canvas. Coordinates are
 * canvas pixels inside a page transform, so preview and output use the
 * same shapes and TrueType outlines. Included by petersburg.c. */

#include <stdarg.h>
#ifdef _WIN32
#include <shellapi.h>
#include <winspool.h>
#include <wchar.h>
#endif
#if !defined(_WIN32) && !defined(MOSCOW_GUI_SHIM_H)
#include <dlfcn.h>
#include <unistd.h>
#endif

typedef struct {
    char *text;
    size_t used, capacity;
    int failed;
} pb_pdf_buffer;

static void pb_pdf_add(pb_pdf_buffer *b, const char *format, ...)
{
    char piece[192];
    va_list args;
    int n;
    if (b->failed)
        return;
    va_start(args, format);
    n = vsnprintf(piece, sizeof(piece), format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(piece) ||
        (size_t)n >= SIZE_MAX - b->used)
    {
        b->failed = 1;
        return;
    }
    if (b->used + (size_t)n + 1 > b->capacity)
    {
        size_t capacity = b->capacity ? b->capacity : 1024;
        char *grown;
        while (capacity < b->used + (size_t)n + 1 && capacity <= SIZE_MAX / 2)
            capacity *= 2;
        if (capacity < b->used + (size_t)n + 1 ||
            (grown = realloc(b->text, capacity)) == NULL)
        {
            b->failed = 1;
            return;
        }
        b->text = grown;
        b->capacity = capacity;
    }
    memcpy(b->text + b->used, piece, (size_t)n + 1);
    b->used += (size_t)n;
}

/* PDF decimals always use a dot, even under a non-English locale. */
static void pb_pdf_number(pb_pdf_buffer *b, double n)
{
    if (!(n > -1000000000.0 && n < 1000000000.0))
    {
        b->failed = 1;
        return;
    }
    unsigned long long fixed = (unsigned long long)(fabs(n) * 1000 + 0.5);
    pb_pdf_add(b, "%s%llu.%03u ", n < 0 && fixed ? "-" : "",
               fixed / 1000, (unsigned)(fixed % 1000));
}

static void pb_pdf_point(pb_pdf_buffer *b, double x, double y, const char *op)
{
    pb_pdf_number(b, x);
    pb_pdf_number(b, y);
    pb_pdf_add(b, "%s", op);
}

static void pb_pdf_rect(pb_pdf_buffer *b, double x, double y,
                        double w, double h, const char *op)
{
    pb_pdf_point(b, x, y, "");
    pb_pdf_point(b, w, h, op);
}

static void pb_pdf_font_text(pb_pdf_buffer *b, const petersburg_shape_t *shape)
{
    const double *v = shape->v;
    ttf_font_t *font = petersburg_font((long)v[3]);
    const unsigned char *s = (const unsigned char *)shape->text;
    static const float identity[6] = {1, 0, 0, 1, 0, 0};
    if (font == NULL)
        return;
    double scale = petersburg_font_scale(font, floor(v[2] + 0.5));
    double baseline = floor(v[1] + font->ascent * scale + 0.5);
    double pen = v[0];
    while (*s && !b->failed)
    {
        int glyph = ttf_glyph_index(font, ttf_utf8_next(&s));
        ttf_outline_t outline = {0};
        outline.scale = (float)scale;
        outline.keep_horizontal = 1;
        ttf_glyph_edges(font, glyph, identity, &outline, 0);
        for (size_t i = 0; i < outline.count; ++i)
        {
            const ttf_edge_t *e = &outline.edges[i];
            double x = floor(pen + 0.5);
            if (i == 0 || outline.edges[i - 1].x1 != e->x0 ||
                          outline.edges[i - 1].y1 != e->y0)
                pb_pdf_point(b, x + e->x0, baseline + e->y0, "m\n");
            pb_pdf_point(b, x + e->x1, baseline + e->y1, "l\n");
        }
        if (outline.count)
            pb_pdf_add(b, "f\n");
        free(outline.edges);
        pen += ttf_advance(font, glyph) * scale;
    }
}

static void pb_pdf_bitmap_text(pb_pdf_buffer *b, const petersburg_shape_t *shape)
{
    const double *v = shape->v;
    int scale = v[2] >= 1 ? (int)v[2] : 1;
    for (size_t i = 0; shape->text[i] && !b->failed; ++i)
    {
        for (int row = 0; row < 7; ++row)
        {
            unsigned char bits = petersburg_glyph(shape->text[i], row);
            for (int col = 0; col < 5; ++col)
                if (bits & (1u << (4 - col)))
                    pb_pdf_rect(b, v[0] + (i * 7 + col) * scale,
                                v[1] + row * scale, scale, scale, "re\n");
        }
    }
    pb_pdf_add(b, "f\n");
}

static char *pb_pdf_canvas(const petersburg_widget_t *canvas, double x,
                           double y, double scale, double w, double h)
{
    pb_pdf_buffer b = {0};
    const double pi = 3.14159265358979323846;
    if (!(scale > 0 && w > 0 && h > 0))
        return NULL;
    pb_pdf_add(&b, "q\n");
    pb_pdf_rect(&b, 0, 0, w, h, "re W n\n");
    pb_pdf_point(&b, 1 / scale, 0, "0 ");
    pb_pdf_point(&b, -1 / scale, -x / scale, "");
    pb_pdf_number(&b, h + y / scale);
    pb_pdf_add(&b, "cm\n1 J 1 j\n");
    for (size_t i = 0; i < canvas->shape_count && !b.failed; ++i)
    {
        const petersburg_shape_t *s = &canvas->shapes[i];
        const double *v = s->v;
        double red = ((s->color >> 16) & 255) / 255.0;
        double green = ((s->color >> 8) & 255) / 255.0;
        double blue = (s->color & 255) / 255.0;
        int stroke = s->kind == PETERSBURG_SHAPE_LINE ||
                     s->kind == PETERSBURG_SHAPE_CIRCLE ||
                     s->kind == PETERSBURG_SHAPE_ARC ||
                     s->kind == PETERSBURG_SHAPE_RECT;
        pb_pdf_point(&b, red, green, "");
        pb_pdf_number(&b, blue);
        pb_pdf_add(&b, stroke ? "RG\n" : "rg\n");
        if (stroke)
        {
            pb_pdf_number(&b, s->width > 0 ? s->width : 1);
            pb_pdf_add(&b, "w\n");
        }
        switch (s->kind)
        {
        case PETERSBURG_SHAPE_FILL:
        case PETERSBURG_SHAPE_RECT:
            pb_pdf_rect(&b, v[0], v[1], v[2], v[3], stroke ? "re S\n" : "re f\n");
            break;
        case PETERSBURG_SHAPE_LINE:
            pb_pdf_point(&b, v[0], v[1], "m ");
            pb_pdf_point(&b, v[2], v[3], "l S\n");
            break;
        case PETERSBURG_SHAPE_CIRCLE:
        case PETERSBURG_SHAPE_ARC:
        {
            double start = s->kind == PETERSBURG_SHAPE_ARC ? v[3] * pi / 180 : 0;
            double sweep = s->kind == PETERSBURG_SHAPE_ARC ? (v[4] - v[3]) * pi / 180 : 2 * pi;
            if (sweep <= 0)
                sweep += 2 * pi;
            int segments = petersburg_arc_segments(v[2], sweep);
            for (int k = 0; k <= segments; ++k)
            {
                double angle = start + sweep * k / segments;
                pb_pdf_point(&b, v[0] + v[2] * cos(angle),
                             v[1] - v[2] * sin(angle), k ? "l\n" : "m\n");
            }
            pb_pdf_add(&b, "S\n");
            break;
        }
        case PETERSBURG_SHAPE_TEXT:
            pb_pdf_bitmap_text(&b, s);
            break;
        case PETERSBURG_SHAPE_FONT_TEXT:
            pb_pdf_font_text(&b, s);
            break;
        case PETERSBURG_SHAPE_IMAGE:
            b.failed = 1;
            break;
        }
    }
    pb_pdf_add(&b, "Q\n");
    if (!b.failed)
        return b.text;
    free(b.text);
    return NULL;
}

#if !defined(_WIN32) && !defined(MOSCOW_GUI_SHIM_H)
/* Use the CUPS 2 ABI when available, without imposing a build dependency. */
typedef struct { const char *name, *value; } pb_cups_option;
typedef struct {
    const char *name, *instance;
    int is_default, num_options;
    pb_cups_option *options;
} pb_cups_dest;

static void *pb_cups_open(void)
{
#ifdef __APPLE__
    return dlopen("/usr/lib/libcups.2.dylib", RTLD_LAZY | RTLD_LOCAL);
#else
    return dlopen("libcups.so.2", RTLD_LAZY | RTLD_LOCAL);
#endif
}
#endif

#ifdef _WIN32
static void pb_windows_printers(pb_pdf_buffer *options)
{
    HMODULE spooler = LoadLibraryW(L"winspool.drv");
    if (spooler == NULL)
        return;
    typedef BOOL (WINAPI *enum_fn)(DWORD, LPWSTR, DWORD, LPBYTE, DWORD, LPDWORD, LPDWORD);
    enum_fn enumerate = (enum_fn)GetProcAddress(spooler, "EnumPrintersW");
    if (enumerate != NULL)
    {
        DWORD needed = 0, count = 0;
        DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
        enumerate(flags, NULL, 4, NULL, 0, &needed, &count);
        PRINTER_INFO_4W *dests = needed ? malloc(needed) : NULL;
        if (dests != NULL &&
            enumerate(flags, NULL, 4, (LPBYTE)dests, needed, &needed, &count))
        {
            for (DWORD i = 0; i < count; ++i)
            {
                char name[180];
                if (WideCharToMultiByte(CP_UTF8, 0, dests[i].pPrinterName, -1,
                                        name, sizeof(name), NULL, NULL) &&
                    strchr(name, '|') == NULL && strchr(name, '"') == NULL)
                    pb_pdf_add(options, "|%s", name);
            }
        }
        free(dests);
    }
    FreeLibrary(spooler);
}

static int pb_windows_print(const char *printer, const char *path)
{
    WCHAR file[32768], parameters[184], name[180];
    if (strchr(printer, '"') || (printer[0] && printer[strlen(printer) - 1] == '\\') ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, file, 32768) ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, printer, -1, name, 180))
        return 0;
    parameters[0] = L'"';
    size_t n = wcslen(name);
    memcpy(parameters + 1, name, n * sizeof(WCHAR));
    parameters[n + 1] = L'"';
    parameters[n + 2] = 0;
    return (INT_PTR)ShellExecuteW(NULL, L"printto", file, parameters, NULL, SW_HIDE) > 32;
}
#endif

static char *pb_pdf_printers(void)
{
    pb_pdf_buffer options = {0};
    pb_pdf_add(&options, "Print to PDF");
#ifdef _WIN32
    pb_windows_printers(&options);
#elif !defined(MOSCOW_GUI_SHIM_H)
    void *cups = pb_cups_open();
    if (cups != NULL)
    {
        int (*get_dests)(pb_cups_dest **);
        void (*free_dests)(int, pb_cups_dest *);
        *(void **)(&get_dests) = dlsym(cups, "cupsGetDests");
        *(void **)(&free_dests) = dlsym(cups, "cupsFreeDests");
        if (get_dests && free_dests)
        {
            pb_cups_dest *dests = NULL;
            int n = get_dests(&dests);
            for (int i = 0; i < n; ++i)
                if (dests[i].instance == NULL && strchr(dests[i].name, '|') == NULL &&
                    strlen(dests[i].name) < 180)
                    pb_pdf_add(&options, "|%s", dests[i].name);
            free_dests(n, dests);
        }
        dlclose(cups);
    }
#endif
    if (!options.failed)
        return options.text;
    free(options.text);
    return NULL;
}

static int pb_pdf_submit(const char *printer, const char *pdf, const char *media,
                         const char *path)
{
#ifdef _WIN32
    (void)pdf;
    (void)media;
    return pb_windows_print(printer, path);
#elif !defined(MOSCOW_GUI_SHIM_H)
    (void)path;
    void *cups = pb_cups_open();
    int status = 0;
    if (cups)
    {
        int (*temp_fd)(char *, int);
        int (*print_file)(const char *, const char *, const char *, int, pb_cups_option *);
        char path[4096];
        *(void **)(&temp_fd) = dlsym(cups, "cupsTempFd");
        *(void **)(&print_file) = dlsym(cups, "cupsPrintFile");
        int fd = temp_fd && print_file ? temp_fd(path, sizeof(path)) : -1;
        if (fd >= 0)
        {
            size_t left = strlen(pdf);
            int complete = 1;
            while (left > 0)
            {
                ssize_t count = write(fd, pdf, left);
                if (count < 0 && errno == EINTR)
                    continue;
                if (count <= 0)
                {
                    complete = 0;
                    break;
                }
                left -= (size_t)count;
                pdf += count;
            }
            if (close(fd) == 0 && complete)
            {
                pb_cups_option option = {"media", media};
                status = print_file(printer, path, "USSR document", 1, &option);
            }
            unlink(path);
        }
        dlclose(cups);
    }
    return status;
#else
    (void)printer;
    (void)pdf;
    (void)media;
    (void)path;
    return 0;
#endif
}
