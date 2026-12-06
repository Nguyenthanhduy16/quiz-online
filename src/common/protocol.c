#include "quiz/protocol.h"

#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 16 };
#define MAX_SAFE_INTEGER 9007199254740991.0

typedef struct {
    bool version;
    bool id;
    bool seq;
} IntegerFields;

static bool utf8_valid(const unsigned char *bytes, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        unsigned char lead = bytes[i];
        if (lead < 0x80) {
            continue;
        }

        size_t rest;
        if (lead >= 0xc2 && lead <= 0xdf) {
            rest = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            rest = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            rest = 3;
        } else {
            return false;
        }
        if (rest >= size - i) {
            return false;
        }
        unsigned char next = bytes[i + 1];
        if ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next >= 0xa0) ||
            (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next >= 0x90)) {
            return false;
        }
        while (rest-- != 0) {
            if ((bytes[++i] & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool hex_digit(char c)
{
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool scan_string(const char **cursor, const char *end)
{
    const char *p = *cursor + 1;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') {
            *cursor = p;
            return true;
        }
        if (c < 0x20) {
            return false;
        }
        if (c != '\\') {
            continue;
        }
        if (p == end || *p == '\0') {
            return false;
        }
        char escape = *p++;
        if (escape != 'u') {
            if (strchr("\"\\/bfnrt", escape) == NULL) {
                return false;
            }
            continue;
        }
        if (end - p < 4 ||
            !hex_digit(p[0]) || !hex_digit(p[1]) || !hex_digit(p[2]) ||
            !hex_digit(p[3]) || memcmp(p, "0000", 4) == 0) {
            return false;
        }
        p += 4;
    }
    return false;
}

static bool scan_number(const char **cursor, const char *end, bool *integer)
{
    const char *p = *cursor;
    if (*p == '-') {
        ++p;
    }
    if (p == end || !digit(*p)) {
        return false;
    }
    if (*p++ != '0') {
        while (p < end && digit(*p)) {
            ++p;
        }
    } else if (p < end && digit(*p)) {
        return false;
    }

    *integer = true;
    if (p < end && *p == '.') {
        *integer = false;
        ++p;
        if (p == end || !digit(*p)) {
            return false;
        }
        while (p < end && digit(*p)) {
            ++p;
        }
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        *integer = false;
        ++p;
        if (p < end && (*p == '-' || *p == '+')) {
            ++p;
        }
        if (p == end || !digit(*p)) {
            return false;
        }
        while (p < end && digit(*p)) {
            ++p;
        }
    }
    *cursor = p;
    return true;
}

static void record_integer(IntegerFields *fields, const char *name)
{
    if (strcmp(name, "v") == 0) {
        fields->version = true;
    } else if (strcmp(name, "id") == 0) {
        fields->id = true;
    } else if (strcmp(name, "seq") == 0) {
        fields->seq = true;
    }
}

/* cJSON handles the grammar and decoding. Check token spellings and bound nesting
 * before parsing, then pair top-level number tokens with the decoded member names. */
static bool scan_tokens(const char *p, const char *end, const cJSON *member,
                        IntegerFields *fields)
{
    int depth = 0;
    while (p < end) {
        char c = *p;
        if (c == '"') {
            if (!scan_string(&p, end)) {
                return false;
            }
            continue;
        }
        if (c == '-' || digit(c)) {
            bool integer;
            if (!scan_number(&p, end, &integer)) {
                return false;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            if (++depth > MAX_DEPTH) {
                return false;
            }
        } else if (c == '}' || c == ']') {
            if (--depth < 0) {
                return false;
            }
        } else if (c == ':' && depth == 1 && member != NULL) {
            const char *value = p + 1;
            while (value < end && space(*value)) {
                ++value;
            }
            bool integer;
            if (cJSON_IsNumber(member) && value < end &&
                scan_number(&value, end, &integer) && integer) {
                record_integer(fields, member->string);
            }
            member = member->next;
        } else if (c == 't' || c == 'f' || c == 'n') {
            const char *literal = c == 't' ? "true" : c == 'f' ? "false" : "null";
            size_t size = strlen(literal);
            if ((size_t)(end - p) < size || memcmp(p, literal, size) != 0) {
                return false;
            }
            p += size;
            continue;
        } else if (!space(c) && c != ',' && c != ':') {
            return false;
        }
        ++p;
    }
    return depth == 0;
}

static int compare_keys(const void *left, const void *right)
{
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

static bool unique_keys(const cJSON *object, size_t count)
{
    if (count < 2) {
        return true;
    }
    const char **keys = malloc(count * sizeof(*keys));
    if (keys == NULL) {
        return false;
    }
    size_t i = 0;
    for (const cJSON *item = object->child; item != NULL; item = item->next) {
        keys[i++] = item->string;
    }
    qsort(keys, count, sizeof(*keys), compare_keys);
    bool unique = true;
    for (i = 1; i < count; ++i) {
        if (strcmp(keys[i - 1], keys[i]) == 0) {
            unique = false;
            break;
        }
    }
    free(keys);
    return unique;
}

static bool valid_tree(const cJSON *value)
{
    size_t count = 0;
    for (const cJSON *item = value->child; item != NULL; item = item->next) {
        if (!valid_tree(item)) {
            return false;
        }
        ++count;
    }
    return !cJSON_IsObject(value) || unique_keys(value, count);
}

static cJSON *parse_object(const char *body, size_t size, IntegerFields *fields)
{
    if (size == 0 || size > QUIZ_FRAME_MAX ||
        !utf8_valid((const unsigned char *)body, size) ||
        !scan_tokens(body, body + size, NULL, NULL)) {
        return NULL;
    }
    const char *end;
    cJSON *root = cJSON_ParseWithLengthOpts(body, size, &end, false);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return NULL;
    }
    while (end < body + size && space(*end)) {
        ++end;
    }
    if (end != body + size || !valid_tree(root) ||
        !scan_tokens(body, body + size, root->child, fields)) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

static cJSON *field(cJSON *object, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static bool equals(const cJSON *value, const char *text)
{
    return cJSON_IsString(value) && strcmp(value->valuestring, text) == 0;
}

static bool positive_id(const cJSON *value, bool integer, double max)
{
    return integer && cJSON_IsNumber(value) &&
           value->valuedouble >= 1 && value->valuedouble <= max;
}

QuizRequestStatus quiz_request_parse(const char *body, size_t size, QuizRequest *request)
{
    *request = (QuizRequest){0};
    IntegerFields fields = {0};
    cJSON *root = parse_object(body, size, &fields);
    request->message = root;

    cJSON *id = field(root, "id");
    cJSON *op = field(root, "op");
    if (!positive_id(id, fields.id, QUIZ_REQUEST_ID_MAX) || !cJSON_IsString(op)) {
        return QUIZ_REQUEST_FATAL;
    }
    request->id = (int)id->valuedouble;
    request->op = op->valuestring;
    request->data = field(root, "data");

    cJSON *version = field(root, "v");
    if (!fields.version || !equals(field(root, "kind"), "REQUEST")) {
        return QUIZ_REQUEST_INVALID;
    }
    if (version->valuedouble != QUIZ_PROTOCOL_VERSION) {
        return QUIZ_REQUEST_UNSUPPORTED;
    }
    if (request->op[0] == '\0' || !cJSON_IsObject(request->data) ||
        cJSON_GetArraySize(root) != 5) {
        return QUIZ_REQUEST_INVALID;
    }
    return QUIZ_REQUEST_VALID;
}

static void wipe_string(cJSON *value)
{
    if (cJSON_IsString(value)) {
        quiz_wipe(value->valuestring, strlen(value->valuestring));
    }
}

void quiz_request_clear(QuizRequest *request)
{
    wipe_string(field(field(request->message, "data"), "password"));
    cJSON_Delete(request->message);
}

bool quiz_incoming_parse(const char *body, size_t size, QuizIncoming *incoming)
{
    *incoming = (QuizIncoming){0};
    IntegerFields fields = {0};
    cJSON *root = parse_object(body, size, &fields);
    incoming->message = root;

    cJSON *version = field(root, "v");
    cJSON *kind = field(root, "kind");
    cJSON *data = field(root, "data");
    if (!fields.version || version->valuedouble != QUIZ_PROTOCOL_VERSION) {
        return false;
    }
    if (equals(kind, "EVENT")) {
        cJSON *seq = field(root, "seq");
        cJSON *event = field(root, "event");
        if (cJSON_GetArraySize(root) != 5 || !cJSON_IsObject(data) ||
            !cJSON_IsString(event) || event->valuestring[0] == '\0' ||
            !positive_id(seq, fields.seq, MAX_SAFE_INTEGER)) {
            return false;
        }
        incoming->seq = (int64_t)seq->valuedouble;
        incoming->event = event->valuestring;
        return true;
    }

    cJSON *id = field(root, "id");
    cJSON *op = field(root, "op");
    cJSON *ok = field(root, "ok");
    cJSON *error = field(root, "error");
    if (!equals(kind, "RESPONSE") || cJSON_GetArraySize(root) != 6 ||
        !positive_id(id, fields.id, QUIZ_REQUEST_ID_MAX) || !cJSON_IsString(op) ||
        !cJSON_IsBool(ok)) {
        return false;
    }
    if (cJSON_IsTrue(ok)) {
        if (!cJSON_IsObject(data)) {
            return false;
        }
    } else if (!cJSON_IsObject(error) || cJSON_GetArraySize(error) != 2 ||
               !cJSON_IsString(field(error, "code")) ||
               !cJSON_IsString(field(error, "message"))) {
        return false;
    }
    incoming->id = (int)id->valuedouble;
    incoming->op = op->valuestring;
    return true;
}

static cJSON *message_header(const char *kind, int id, const char *op)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL || cJSON_AddNumberToObject(root, "v", QUIZ_PROTOCOL_VERSION) == NULL ||
        cJSON_AddStringToObject(root, "kind", kind) == NULL ||
        cJSON_AddNumberToObject(root, "id", id) == NULL ||
        cJSON_AddStringToObject(root, "op", op) == NULL) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

static QuizIO enqueue_json(QuizOutput *output, cJSON *root, cJSON *secret)
{
    char *body = root == NULL ? NULL : cJSON_PrintUnformatted(root);
    wipe_string(secret);
    cJSON_Delete(root);
    if (body == NULL) {
        return QUIZ_IO_NO_MEMORY;
    }
    size_t size = strlen(body);
    QuizIO result = quiz_output_push(output, body, size);
    quiz_wipe(body, size);
    cJSON_free(body);
    return result;
}

QuizIO quiz_send_request(QuizOutput *output, int id, const char *op)
{
    cJSON *root = message_header("REQUEST", id, op);
    if (root == NULL || cJSON_AddObjectToObject(root, "data") == NULL) {
        cJSON_Delete(root);
        return QUIZ_IO_NO_MEMORY;
    }
    return enqueue_json(output, root, NULL);
}

QuizIO quiz_send_credentials(QuizOutput *output, int id, const char *op,
                             const char *username, const char *password)
{
    cJSON *root = message_header("REQUEST", id, op);
    cJSON *data = cJSON_AddObjectToObject(root, "data");
    if (data == NULL || cJSON_AddStringToObject(data, "username", username) == NULL) {
        cJSON_Delete(root);
        return QUIZ_IO_NO_MEMORY;
    }
    cJSON *secret = cJSON_AddStringToObject(data, "password", password);
    if (secret == NULL) {
        cJSON_Delete(root);
        return QUIZ_IO_NO_MEMORY;
    }
    return enqueue_json(output, root, secret);
}

QuizIO quiz_send_response(QuizOutput *output, const QuizRequest *request,
                          const char *error, const char *message, int64_t server_time_ms,
                          cJSON *data)
{
    cJSON *root = message_header("RESPONSE", request->id, request->op);
    if (root == NULL || cJSON_AddBoolToObject(root, "ok", error == NULL) == NULL) {
        cJSON_Delete(root);
        cJSON_Delete(data);
        return QUIZ_IO_NO_MEMORY;
    }
    if (data != NULL && error == NULL && cJSON_AddItemToObject(root, "data", data)) {
        return enqueue_json(output, root, NULL);
    }
    if (data != NULL) {
        cJSON_Delete(data);
        cJSON_Delete(root);
        return QUIZ_IO_NO_MEMORY;
    }
    cJSON *payload = cJSON_AddObjectToObject(root, error == NULL ? "data" : "error");
    bool built = false;
    if (payload != NULL) {
        if (error != NULL) {
            built = cJSON_AddStringToObject(payload, "code", error) != NULL &&
                    cJSON_AddStringToObject(payload, "message", message) != NULL;
        } else if (strcmp(request->op, "PING") == 0) {
            built = cJSON_AddNumberToObject(payload, "server_time_ms", (double)server_time_ms) != NULL;
        } else {
            built = cJSON_AddBoolToObject(payload, "closing", true) != NULL;
        }
    }
    if (!built) {
        cJSON_Delete(root);
        return QUIZ_IO_NO_MEMORY;
    }
    return enqueue_json(output, root, NULL);
}

bool quiz_parse_port(const char *text, uint16_t *port)
{
    unsigned value = 0;
    for (const char *p = text; *p != '\0'; ++p) {
        if (!digit(*p)) {
            return false;
        }
        value = value * 10 + (unsigned)(*p - '0');
        if (value > UINT16_MAX) {
            return false;
        }
    }
    if (value == 0) {
        return false;
    }
    *port = (uint16_t)value;
    return true;
}
