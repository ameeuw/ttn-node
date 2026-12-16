#ifndef JSON_CHECKED_H_
#define JSON_CHECKED_H_

// JSON output that is either complete or reported as failed.
//
// serializeJson(doc, String) cannot fail visibly: when the String cannot grow any further (no
// free block of that size on the heap), ArduinoJson drops the rest and the String holds the
// beginning of the document. Its return value is no check either, the last bytes are flushed
// after it was computed. Storing or sending such a text looks like a success. Seen on an ESP32
// without PSRAM: 7 payload definitions (4644 bytes) saved as 3782 bytes while the largest free
// block was 3.7 KB.
//
// Header-only and without Arduino types, unit-tested on the host (test/test_json_checked,
// `pio test -e native`).

#include <ArduinoJson.h>
#include <stddef.h>

// serializeJson() into `out` (an empty String or anything else with length()); false if the
// text is not complete. `out` holds an unusable fragment then.
template <class TDoc, class TString>
bool jsonToString(const TDoc &doc, TString &out)
{
    size_t need = measureJson(doc);
    size_t before = out.length();
    serializeJson(doc, out);
    return out.length() == before + need;
}

// Builds a JSON array from documents that are added one at a time, so the elements never have
// to exist as one large JsonDocument. Writes into a caller-supplied buffer of `capacity` bytes
// (including the terminating 0) and never beyond it. Without a buffer (nullptr) it only
// measures: needed() then says how large the buffer has to be (plus 1 for the 0).
class JsonListWriter
{
public:
    JsonListWriter(char *buffer, size_t capacity) : buf(buffer), cap(buffer ? capacity : 0)
    {
        put('[');
    }

    // Appends one element; false if it did not fit or was not written completely.
    template <class TDoc>
    bool add(const TDoc &element)
    {
        if (count++)
            put(',');
        size_t n = measureJson(element);
        need += n;
        if (!fits(n))
            return ok = false;
        if (serializeJson(element, buf + len, cap - len) != n)
            return ok = false;
        len += n;
        return ok;
    }

    // Closes the array. True if the buffer now holds the complete, 0-terminated text.
    bool finish()
    {
        if (!finished)
            put(']');
        finished = true;
        if (buf && cap)
            buf[ok ? len : 0] = 0; // an incomplete text is not handed out
        return complete();
    }

    bool complete() const { return ok && finished && buf && len == need; }
    size_t needed() const { return need; }               // length of the complete text so far
    size_t length() const { return complete() ? len : 0; } // length of the text in the buffer

private:
    bool fits(size_t n) const { return ok && buf && len + n + 1 <= cap; } // + terminating 0

    void put(char c)
    {
        need++;
        if (!fits(1))
        {
            ok = false;
            return;
        }
        buf[len++] = c;
    }

    char *buf;
    size_t cap;
    size_t len = 0;
    size_t need = 0;
    size_t count = 0;
    bool ok = true;
    bool finished = false;
};

#endif
