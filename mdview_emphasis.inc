/* CommonMark emphasis for '*' and '_'.
 *
 * parse_inline_impl writes every delimiter run to the output as plain text and records it here.
 * When the whole text has been parsed, runs are paired with the CommonMark "process emphasis"
 * algorithm and the output is rewritten with tags. Code spans, links, autolinks and math are
 * consumed before that, so characters inside them can never open or close emphasis. */

typedef struct {
    size_t out;       /* offset of the run in the output, relative to the start of this text */
    size_t pool;      /* this run's slice of the tag pool; its size is orig */
    int orig, count;  /* run length; characters not used yet */
    int opened, closed;
    char ch;
    unsigned char canOpen, canClose;
} EmphRun;

typedef struct { EmphRun* runs; int count, cap; size_t stars; } EmphList;

enum { EMPH_SPACE, EMPH_PUNCT, EMPH_WORD };

static int emph_class(unsigned long c) {
    if (c < 0x80) return isspace((int)c) ? EMPH_SPACE : ispunct((int)c) ? EMPH_PUNCT : EMPH_WORD;
    if (c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000)
        return EMPH_SPACE;
    if ((c > 0xA0 && c < 0xC0 && c != 0xAA && c != 0xAD && c != 0xB2 && c != 0xB3 && c != 0xB5 &&
         c != 0xB9 && c != 0xBA && !(c >= 0xBC && c <= 0xBE)) || c == 0xD7 || c == 0xF7 ||
        (c >= 0x2010 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205E) || (c >= 0x20A0 && c <= 0x20C0) ||
        (c >= 0x2190 && c <= 0x2BFF && !(c >= 0x2460 && c <= 0x249B) && !(c >= 0x24EA && c <= 0x24FF) &&
         !(c >= 0x2776 && c <= 0x2793)) || (c >= 0x3001 && c <= 0x3003) || (c >= 0x1F300 && c <= 0x1FAFF))
        return EMPH_PUNCT;
    return EMPH_WORD;
}

static unsigned long emph_decode(const unsigned char* p, size_t n) {
    int more = p[0] >= 0xF0 ? 3 : p[0] >= 0xE0 ? 2 : p[0] >= 0xC0 ? 1 : 0;
    unsigned long c = more == 3 ? p[0] & 7u : more == 2 ? p[0] & 15u : more == 1 ? p[0] & 31u : p[0];
    for (int k = 1; k <= more; ++k) {
        if ((size_t)k >= n || (p[k] & 0xC0) != 0x80) return 'a';
        c = c << 6 | (p[k] & 63u);
    }
    return c;
}

/* Records the run t[i..i+width). Text edges count as whitespace. */
static void emph_push(EmphList* list, const char* t, size_t len, size_t i, size_t width, size_t out) {
    const unsigned char* u = (const unsigned char*)t;
    size_t b = i, a = i + width;
    int before = EMPH_SPACE, after = EMPH_SPACE;
    if (b > 0) {
        --b;
        while (b > 0 && i - b < 4 && (u[b] & 0xC0) == 0x80) --b;
        before = emph_class(emph_decode(u + b, i - b));
    }
    if (a < len) after = emph_class(emph_decode(u + a, len - a));
    int left = after != EMPH_SPACE && (after != EMPH_PUNCT || before != EMPH_WORD);
    int right = before != EMPH_SPACE && (before != EMPH_PUNCT || after != EMPH_WORD);
    int canOpen = left, canClose = right;
    if (t[i] == '_') {
        canOpen = left && (!right || before == EMPH_PUNCT);
        canClose = right && (!left || after == EMPH_PUNCT);
    }
    if (!canOpen && !canClose) return;
    if (width > 1000000) return;
    if (list->count >= list->cap) {
        int cap = list->cap ? list->cap * 2 : 16;
        EmphRun* runs = (EmphRun*)realloc(list->runs, cap * sizeof(EmphRun));
        if (!runs) return;
        list->runs = runs;
        list->cap = cap;
    }
    EmphRun* r = &list->runs[list->count++];
    memset(r, 0, sizeof(*r));
    r->out = out;
    r->pool = list->stars;
    r->orig = r->count = (int)width;
    r->ch = t[i];
    r->canOpen = (unsigned char)canOpen;
    r->canClose = (unsigned char)canClose;
    list->stars += width;
}

/* Pairs the runs and inserts tags into sb, whose text for this call starts at base. */
static void emph_finish(EmphList* list, StrBuf* sb, size_t base) {
    if (list->count > 1) {
        /* Closing tags fill a run's slice from the front, opening tags from the back, so reading
         * the slice left to right always gives the correct nesting. */
        char* pool = (char*)malloc(list->stars);
        int* prev = (int*)malloc(list->count * sizeof(int));
        char* tail = NULL;
        size_t tailLen = sb->len - base;
        int bottom[2][2][3], top = -1, matched = 0;
        for (int k = 0; k < 12; ++k) bottom[k / 6][k / 3 % 2][k % 3] = -1;
        for (int c = 0; pool && prev && c < list->count; ++c) {
            EmphRun* cl = &list->runs[c];
            while (cl->canClose && cl->count > 0) {
                int* low = &bottom[cl->ch == '_'][cl->canOpen][cl->orig % 3];
                int o = top;
                for (; o > *low; o = prev[o]) {
                    EmphRun* op = &list->runs[o];
                    if (op->ch != cl->ch || !op->canOpen) continue;
                    /* CommonMark "multiple of 3" rule */
                    if ((op->canClose || cl->canOpen) && (op->orig + cl->orig) % 3 == 0 &&
                        (op->orig % 3 || cl->orig % 3)) continue;
                    break;
                }
                if (o <= *low) { *low = top; break; }
                EmphRun* op = &list->runs[o];
                int strong = op->count >= 2 && cl->count >= 2;
                pool[op->pool + op->orig - 1 - op->opened++] = strong ? 'S' : 'E';
                pool[cl->pool + cl->closed++] = strong ? 's' : 'e';
                op->count -= strong ? 2 : 1;
                cl->count -= strong ? 2 : 1;
                matched = 1;
                top = op->count > 0 ? o : prev[o];   /* runs between the pair stay literal */
            }
            if (cl->canOpen && cl->count > 0) { prev[c] = top; top = c; }
        }
        if (matched && (tail = (char*)malloc(tailLen + 1)) != NULL) {
            size_t at = 0;
            memcpy(tail, sb->data + base, tailLen);
            tail[tailLen] = '\0';
            sb->len = base;
            for (int k = 0; k < list->count; ++k) {
                EmphRun* r = &list->runs[k];
                sb_append_slice(sb, tail + at, r->out - at);
                for (int n = 0; n < r->closed; ++n) sb_append(sb, pool[r->pool + n] == 's' ? "</strong>" : "</em>");
                sb_append_slice(sb, tail + r->out, r->count);
                for (int n = r->orig - r->opened; n < r->orig; ++n) sb_append(sb, pool[r->pool + n] == 'S' ? "<strong>" : "<em>");
                at = r->out + r->orig;
            }
            sb_append_slice(sb, tail + at, tailLen - at);
        }
        free(tail);
        free(prev);
        free(pool);
    }
    free(list->runs);
    memset(list, 0, sizeof(*list));
}

/* If a complete code span starts at i, returns the offset just after it, otherwise i. */
static size_t skip_code_span(const char* t, size_t len, size_t i) {
    size_t open = i, e, width;
    while (open < len && t[open] == '`') ++open;
    width = open - i;
    if (!width) return i;
    for (e = open; e < len;) {
        size_t s = e;
        while (e < len && t[e] == '`') ++e;
        if (e - s == width) return e;
        if (e == s) ++e;
    }
    return i;
}

/* Finds the next pair "cc" outside code spans; returns len when there is none. */
static size_t find_pair(const char* t, size_t len, size_t i, char c) {
    while (i + 1 < len) {
        if (t[i] == '`') {
            size_t after = skip_code_span(t, len, i);
            if (after > i) { i = after; continue; }
            while (i < len && t[i] == '`') ++i;
            continue;
        }
        if (t[i] == c && t[i + 1] == c) return i;
        ++i;
    }
    return len;
}
