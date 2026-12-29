#include "json_schema.h"

#include <string.h>

enum { TYPE_NONE, TYPE_STRING, TYPE_INTEGER, TYPE_NUMBER, TYPE_BOOLEAN, TYPE_NULL, TYPE_ENUM };

enum {
    START,      /* before '{' */
    FIRST,      /* after '{': a name or '}' */
    NEXT_NAME,  /* after ',' */
    NAME,       /* inside a member name */
    COLON,
    VALUE,      /* before the value */
    SCALAR,     /* inside a free string, a number or a literal */
    ENUM,       /* inside an enum string */
    AFTER,      /* ',' or '}' */
    DONE
};

/* ---- schema ------------------------------------------------------------ */

/* Walks a text that json_state_feed already accepted as one JSON value and
 * that holds no backslash, so strings end at the next quote. */
typedef struct Cursor {
    const unsigned char *p, *end;
} Cursor;

static int is_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static int peek(Cursor *c) {
    while (c->p < c->end && is_space(*c->p)) ++c->p;
    return c->p < c->end ? *c->p : 0;
}

static int take(Cursor *c, int byte) {
    if (peek(c) != byte) return 0;
    ++c->p;
    return 1;
}

static int take_string(Cursor *c, SchemaText *out) {
    const unsigned char *start;
    if (!take(c, '"')) return 0;
    start = c->p;
    while (c->p < c->end && *c->p != '"') ++c->p;
    if (c->p == c->end) return 0;
    out->bytes = start;
    out->length = (uint32_t)(c->p - start);
    ++c->p;
    return 1;
}

static void skip_value(Cursor *c) {
    uint32_t depth = 0;
    SchemaText ignored;
    do {
        int b = peek(c);
        if (b == '"') take_string(c, &ignored);
        else if (b == '{' || b == '[') { ++depth; ++c->p; }
        else if (b == '}' || b == ']') { --depth; ++c->p; }
        else if (b == ',' || b == ':') ++c->p;
        else
            while (c->p < c->end && !is_space(*c->p) && !strchr(",]}:", *c->p)) ++c->p;
    } while (depth && c->p < c->end);
}

static int equals(SchemaText t, const char *s) {
    return t.length == strlen(s) && !memcmp(t.bytes, s, t.length);
}

static int same_text(SchemaText a, SchemaText b) {
    return a.length == b.length && !memcmp(a.bytes, b.bytes, a.length);
}

/* The next member of an object whose '{' was taken: its name, with the cursor
 * on the value. Returns 0 at the closing brace or -1 on an invalid member. */
static int next_member(Cursor *c, SchemaText *name) {
    take(c, ',');
    if (take(c, '}')) return 0;
    if (!take_string(c, name) || !take(c, ':')) return -1;
    return 1;
}

#define REFUSE(...) return sm_set(SM_ERR_FORMAT, __VA_ARGS__)
#define SHOWN(t) (int)((t).length > JSON_SCHEMA_MAX_NAME ? JSON_SCHEMA_MAX_NAME : (t).length), (const char *)(t).bytes

static sm_status parse_enum(Cursor *c, SchemaProperty *p) {
    SchemaText v;
    uint32_t i;
    if (!take(c, '[')) REFUSE("\"enum\" of property \"%.*s\" must be an array of strings", SHOWN(p->name));
    while (!take(c, ']')) {
        if (!take_string(c, &v)) REFUSE("\"enum\" of property \"%.*s\" takes only strings", SHOWN(p->name));
        if (v.length > JSON_SCHEMA_MAX_VALUE)
            REFUSE("an enum string of property \"%.*s\" is longer than %u bytes", SHOWN(p->name), JSON_SCHEMA_MAX_VALUE);
        if (p->count == JSON_SCHEMA_MAX_ENUM)
            REFUSE("property \"%.*s\" has more than %u enum entries", SHOWN(p->name), JSON_SCHEMA_MAX_ENUM);
        for (i = 0; i < p->count; ++i)
            if (same_text(p->values[i], v)) REFUSE("duplicate enum entry in property \"%.*s\"", SHOWN(p->name));
        p->values[p->count++] = v;
        take(c, ',');
    }
    if (!p->count) REFUSE("empty \"enum\" in property \"%.*s\"", SHOWN(p->name));
    return SM_OK;
}

static sm_status parse_property(Cursor *c, SchemaProperty *p) {
    static const char *const names[] = {"string", "integer", "number", "boolean", "null"};
    SchemaText key, v;
    uint32_t type = TYPE_NONE, i;
    int member, has_enum = 0;
    if (!take(c, '{')) REFUSE("the schema of property \"%.*s\" must be an object", SHOWN(p->name));
    while ((member = next_member(c, &key)) > 0) {
        if (equals(key, "type")) {
            if (type) REFUSE("duplicate \"type\" in property \"%.*s\"", SHOWN(p->name));
            if (!take_string(c, &v)) REFUSE("\"type\" of property \"%.*s\" must be one string", SHOWN(p->name));
            for (i = 0; i < sizeof(names) / sizeof(*names); ++i)
                if (equals(v, names[i])) type = TYPE_STRING + i;
            if (!type)
                REFUSE("unsupported type of property \"%.*s\": use string, integer, number, boolean or null",
                       SHOWN(p->name));
        } else if (equals(key, "enum")) {
            if (has_enum) REFUSE("duplicate \"enum\" in property \"%.*s\"", SHOWN(p->name));
            has_enum = 1;
            if (parse_enum(c, p) != SM_OK) return sm_last_status();
        } else REFUSE("unsupported keyword \"%.*s\" in property \"%.*s\"", SHOWN(key), SHOWN(p->name));
    }
    if (member < 0) REFUSE("invalid property schema member");
    if (has_enum && type && type != TYPE_STRING)
        REFUSE("property \"%.*s\": \"enum\" is supported only for strings", SHOWN(p->name));
    if (!has_enum && !type) REFUSE("property \"%.*s\" needs \"type\" or \"enum\"", SHOWN(p->name));
    p->type = has_enum ? TYPE_ENUM : type;
    return SM_OK;
}

static sm_status parse_properties(Cursor *c, JsonSchema *s) {
    SchemaText name;
    uint32_t i;
    int member;
    if (!take(c, '{')) REFUSE("\"properties\" must be an object");
    while ((member = next_member(c, &name)) > 0) {
        SchemaProperty *p;
        if (name.length > JSON_SCHEMA_MAX_NAME)
            REFUSE("a property name is longer than %u bytes", JSON_SCHEMA_MAX_NAME);
        if (s->count == JSON_SCHEMA_MAX_PROPERTIES) REFUSE("more than %u properties", JSON_SCHEMA_MAX_PROPERTIES);
        for (i = 0; i < s->count; ++i)
            if (same_text(s->properties[i].name, name)) REFUSE("duplicate property \"%.*s\"", SHOWN(name));
        p = &s->properties[s->count++];
        p->name = name;
        if (parse_property(c, p) != SM_OK) return sm_last_status();
    }
    if (member < 0) REFUSE("invalid member in \"properties\"");
    return SM_OK;
}

static sm_status parse_required(Cursor *c, JsonSchema *s) {
    SchemaText name;
    uint32_t i;
    if (!take(c, '[')) REFUSE("\"required\" must be an array of property names");
    while (!take(c, ']')) {
        if (!take_string(c, &name)) REFUSE("\"required\" must be an array of property names");
        for (i = 0; i < s->count && !same_text(s->properties[i].name, name); ++i) {}
        if (i == s->count) REFUSE("\"required\" names an unknown property: \"%.*s\"", SHOWN(name));
        if (s->required >> i & 1u) REFUSE("duplicate \"required\" entry: \"%.*s\"", SHOWN(name));
        s->required |= 1u << i;
        take(c, ',');
    }
    return SM_OK;
}

sm_status json_schema_parse(JsonSchema *s, const unsigned char *text, size_t n) {
    static const char *const keywords[] = {"type", "properties", "additionalProperties", "required"};
    enum { TYPE, PROPERTIES, CLOSED, REQUIRED, KEYWORDS };
    Cursor c, at[KEYWORDS];
    SchemaText key, v;
    JsonState json;
    size_t i;
    uint32_t k;
    int member;
    memset(s, 0, sizeof(*s));
    memset(at, 0, sizeof(at));
    if (n > JSON_SCHEMA_MAX_BYTES) REFUSE("the schema is larger than %u bytes", JSON_SCHEMA_MAX_BYTES);
    json_state_init(&json);
    for (i = 0; i < n; ++i)
        if (!json_state_feed(&json, text + i, 1)) REFUSE("not one valid UTF-8 JSON value (byte %u)", (unsigned)i);
    if (!json_state_complete(&json)) REFUSE("not one valid UTF-8 JSON value: it ends too early");
    if (memchr(text, '\\', n)) REFUSE("escape sequences are not supported in a schema: write the characters literally");

    c.p = text;
    c.end = text + n;
    if (!take(&c, '{')) REFUSE("the schema must be an object");
    while ((member = next_member(&c, &key)) > 0) {
        for (k = 0; k < KEYWORDS && !equals(key, keywords[k]); ++k) {}
        if (k == KEYWORDS) REFUSE("unsupported keyword \"%.*s\"", SHOWN(key));
        if (at[k].p) REFUSE("duplicate keyword \"%s\"", keywords[k]);
        at[k] = c;
        skip_value(&c);
    }
    if (member < 0) REFUSE("invalid top-level schema member");
    if (!at[TYPE].p || !take_string(&at[TYPE], &v) || !equals(v, "object"))
        REFUSE("the top level needs \"type\": \"object\"");
    if (!at[CLOSED].p || peek(&at[CLOSED]) != 'f') REFUSE("the top level needs \"additionalProperties\": false");
    if (!at[PROPERTIES].p) REFUSE("the top level needs \"properties\"");
    if (parse_properties(&at[PROPERTIES], s) != SM_OK) return sm_last_status();
    if (at[REQUIRED].p && parse_required(&at[REQUIRED], s) != SM_OK) return sm_last_status();
    return sm_set(SM_OK, "%s", "");
}

/* ---- output ------------------------------------------------------------ */

void schema_state_init(SchemaState *state) { memset(state, 0, sizeof(*state)); }

int schema_state_complete(const SchemaState *state) { return state->phase == DONE; }

static uint32_t low_bits(uint32_t n) { return n >= 32 ? UINT32_MAX : (1u << n) - 1u; }

/* One byte of a name (count = properties) or of an enum string. Returns the
 * index matched when c closes it, -1 when it goes on, -2 when nothing can. */
static int match_byte(const JsonSchema *s, SchemaState *st, unsigned char c) {
    const int names = st->phase == NAME;
    const SchemaProperty *p = &s->properties[st->property];
    const uint32_t count = names ? s->count : p->count;
    uint32_t i, left = 0;
    for (i = 0; i < count; ++i) {
        const SchemaText *t = names ? &s->properties[i].name : &p->values[i];
        if (!(st->candidates >> i & 1u)) continue;
        if (c == '"') {
            if (t->length == st->position) return (int)i;
        } else if (t->length > st->position && t->bytes[st->position] == c) left |= 1u << i;
    }
    if (!left) return -2;
    st->candidates = left;
    ++st->position;
    return -1;
}

static void end_value(SchemaState *st) {
    memset(&st->value, 0, sizeof(st->value));
    st->property = 0;
    st->phase = AFTER;
}

static int scalar_byte(const JsonSchema *s, SchemaState *st, unsigned char c) {
    if (!json_state_feed(&st->value, &c, 1)) return 0;
    /* A number stays open; strings and literals end with their last byte. */
    if (s->properties[st->property].type != TYPE_INTEGER && s->properties[st->property].type != TYPE_NUMBER &&
        json_state_complete(&st->value))
        end_value(st);
    return 1;
}

static int start_value(const JsonSchema *s, SchemaState *st, unsigned char c) {
    const SchemaProperty *p = &s->properties[st->property];
    int ok = 0;
    switch (p->type) {
    case TYPE_ENUM:
        if (c != '"') return 0;
        st->phase = ENUM;
        st->candidates = low_bits(p->count);
        return 1;
    case TYPE_STRING: ok = c == '"'; break;
    case TYPE_INTEGER:
    case TYPE_NUMBER: ok = c == '-' || (c >= '0' && c <= '9'); break;
    case TYPE_BOOLEAN: ok = c == 't' || c == 'f'; break;
    default: ok = c == 'n'; break;
    }
    if (!ok) return 0;
    st->phase = SCALAR;
    return scalar_byte(s, st, c);
}

static int step(const JsonSchema *s, SchemaState *st, unsigned char c) {
    int found;
    if (st->phase == SCALAR) {
        const uint32_t type = s->properties[st->property].type;
        if (type != TYPE_INTEGER && type != TYPE_NUMBER) return scalar_byte(s, st, c);
        if (!is_space(c) && c != ',' && c != '}') {
            if (type == TYPE_INTEGER && (c == '.' || c == 'e' || c == 'E')) return 0;
            return scalar_byte(s, st, c);
        }
        if (!json_state_complete(&st->value)) return 0;
        end_value(st); /* c is what follows the number */
    }
    if (st->phase == NAME || st->phase == ENUM) {
        found = match_byte(s, st, c);
        if (found == -2) return 0;
        if (found == -1) return 1;
        st->candidates = 0;
        st->position = 0;
        if (st->phase == NAME) {
            st->property = (uint8_t)found;
            st->used |= 1u << found;
            st->phase = COLON;
        } else end_value(st);
        return 1;
    }
    if (is_space(c)) return 1;
    switch (st->phase) {
    case START:
        if (c != '{') return 0;
        st->phase = FIRST;
        return 1;
    case FIRST:
    case NEXT_NAME:
    case AFTER:
        if (c == '}' && st->phase != NEXT_NAME) {
            if ((st->used & s->required) != s->required) return 0;
            st->phase = DONE;
            return 1;
        }
        if (st->phase == AFTER) {
            if (c != ',' || st->used == low_bits(s->count)) return 0;
            st->phase = NEXT_NAME;
            return 1;
        }
        if (c != '"' || st->used == low_bits(s->count)) return 0;
        st->phase = NAME;
        st->candidates = low_bits(s->count) & ~st->used;
        return 1;
    case COLON:
        if (c != ':') return 0;
        st->phase = VALUE;
        return 1;
    case VALUE:
        return start_value(s, st, c);
    default: /* DONE */
        return 0;
    }
}

int schema_state_feed(const JsonSchema *s, SchemaState *state, const unsigned char *bytes, size_t n) {
    SchemaState next = *state;
    size_t i;
    for (i = 0; i < n; ++i)
        if (!step(s, &next, bytes[i])) return 0;
    *state = next;
    return 1;
}
