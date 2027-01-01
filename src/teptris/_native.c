/* teptris._native — TOML 1.1 parser/writer binding (Python C API).

Eager path: `loads(data)` parses TOML into nested dict/list/leaf objects.
Lazy path: `loads_lazy(data)` returns a `LazyNode` wrapping the parsed
tree — host objects materialize only on access (`[]` for tables/arrays,
`value()` for scalars, `to_dict()` / `to_list()` to flatten).

The C ABI for both paths lives in libteptris (`teptris/teptris.h`). The
lazy twin avoids materializing the intermediate dict/list for the many
shape where only a small subset of the tree is touched (teptris#79). */
#define PY_SSIZE_T_CLEAN
/* The floor is 3.10: no limited-API build exists, so the extension
 * always compiles against the full C API (borrowed UTF-8 reads,
 * datetime.h fast paths). */
#include <Python.h>
#include <Python.h>
#include "teptris/schema.h"
#include "teptris/teptris.h"

/* Borrowed UTF-8 access for dump keys and string values: the floor
 * is 3.10 and every wheel builds against the full C API, so the
 * zero-copy read is unconditional. (History: the old cp39-abi3 line
 * compiled this behind the limited API - its symbol set excludes the
 * 3.10+ read - and kept the allocating AsUTF8String.) */
static const char *w_key_borrow(PyObject *k, Py_ssize_t *len) {
    return PyUnicode_AsUTF8AndSize(k, len);
}

#include "teptris/plan.h"

/* version-specific wheels build WITHOUT the limited API: the full
 * datetime.h C-API replaces the generic-call materialization
 * (measured 51% of datetime_heavy load:
 * PyArg_ParseTupleAndKeywords inside type_call). The abi3 line keeps
 * the cached-callables path. */
/* The full datetime.h C-API replaces the generic-call
 * materialization everywhere (measured 51% of datetime_heavy
 * load: PyArg_ParseTupleAndKeywords inside type_call). The
 * old abi3 line's cached-callables path is gone with the
 * 3.9 floor. */
#define TEPTRIS_FAST_DT 1

#include <datetime.h>
/* aware datetimes reuse one timezone object per offset: offsets are
 * bounded (~56 real zone offsets), the cache lives for the module.
 * Free-threaded (Py_GIL_DISABLED) builds need the lock: the cache is
 * the only shared mutable state in the module, and the lookup-insert
 * pattern is a read-modify-write. */
static PyObject *tep_tz_cache;
static PyThread_type_lock tep_tz_lock;

static PyObject *TomlDecodeError;
/* datetime module callables: the load side only needs them below
 * 3.13 (fast path = datetime.h C-API there); the dump side reads
 * them in every build */
static PyObject *tep_dt_datetime, *tep_dt_date, *tep_dt_time,
    *tep_dt_timedelta, *tep_dt_timezone;

/* strong-ref attr read as long; def on missing/invalid (datetime
 * attributes always exist on well-formed instances) */
static long attr_long(PyObject *v, const char *name) {
    PyObject *a = PyObject_GetAttrString(v, name);
    if (a == NULL) { PyErr_Clear(); return 0; }
    long r = PyLong_AsLong(a);
    Py_DECREF(a);
    if (r == -1 && PyErr_Occurred()) { PyErr_Clear(); return 0; }
    return r;
}

static PyObject *obj_from_node(const teptris_node *n) {
    switch (teptris_node_kind(n)) {
    case TEPTRIS_TABLE: {
        size_t len = teptris_node_table_length(n);
        PyObject *h = PyDict_New();
        if (!h) return NULL;
        for (size_t i = 0; i < len; i++) {
            teptris_view key;
            const teptris_node *v = teptris_node_table_at(n, i, &key);
            PyObject *k = PyUnicode_DecodeUTF8(key.ptr, (Py_ssize_t)key.len, "replace");
            if (!k) { Py_DECREF(h); return NULL; }
            PyObject *val = obj_from_node(v);
            if (!val) { Py_DECREF(k); Py_DECREF(h); return NULL; }
            int rc = PyDict_SetItem(h, k, val);
            Py_DECREF(k); Py_DECREF(val);
            if (rc < 0) { Py_DECREF(h); return NULL; }
        }
        return h;
    }
    case TEPTRIS_ARRAY: {
        size_t len = teptris_node_array_length(n);
        PyObject *a = PyList_New((Py_ssize_t)len);
        if (!a) return NULL;
        for (size_t i = 0; i < len; i++) {
            PyObject *v = obj_from_node(teptris_node_array_at(n, i));
            if (!v) { Py_DECREF(a); return NULL; }
            /* SetItem steals v on both success and failure */
            if (PyList_SetItem(a, (Py_ssize_t)i, v) < 0) {
                Py_DECREF(a); return NULL;
            }
        }
        return a;
    }
    case TEPTRIS_STRING: {
        teptris_view s;
        teptris_node_string(n, &s);
        return PyUnicode_DecodeUTF8(s.ptr, (Py_ssize_t)s.len, "replace");
    }
    case TEPTRIS_INTEGER: {
        int64_t v = 0; teptris_node_integer(n, &v);
        return PyLong_FromLongLong(v);
    }
    case TEPTRIS_FLOAT: {
        double v = 0; teptris_node_float(n, &v);
        return PyFloat_FromDouble(v);
    }
    case TEPTRIS_BOOLEAN: {
        bool v = false; teptris_node_boolean(n, &v);
        return PyBool_FromLong(v ? 1 : 0);
    }
    default: {
        teptris_datetime d; teptris_node_datetime(n, &d);
        switch (teptris_node_kind(n)) {
        case TEPTRIS_DATE_LOCAL:
            return PyDate_FromDate(d.year, d.month, d.day);
        case TEPTRIS_TIME_LOCAL:
            return PyTime_FromTime(d.hour, d.minute, d.second,
                                   (int)(d.nanosecond / 1000));
        default:
            break;
        }
        if (teptris_node_kind(n) != TEPTRIS_DATETIME_OFFSET) {
            return PyDateTime_FromDateAndTime(
                d.year, d.month, d.day, d.hour, d.minute, d.second,
                (int)(d.nanosecond / 1000));
        }
        /* aware: build once, with the cached per-offset timezone
         * (timezone(timedelta(seconds=off))) - no discarded naive
         * intermediate */
        {
            PyObject *off = PyLong_FromLong((long)d.offset_seconds);
            if (off == NULL) return NULL;
            PyThread_acquire_lock(tep_tz_lock, WAIT_LOCK);
            PyObject *tz = PyDict_GetItemWithError(tep_tz_cache, off);
            if (tz == NULL) {
                if (PyErr_Occurred()) {
                    PyThread_release_lock(tep_tz_lock);
                    Py_DECREF(off);
                    return NULL;
                }
                PyObject *delta = PyDelta_FromDSU(0, d.offset_seconds, 0);
                if (delta == NULL) {
                    PyThread_release_lock(tep_tz_lock);
                    Py_DECREF(off);
                    return NULL;
                }
                tz = PyTimeZone_FromOffset(delta);
                Py_DECREF(delta);
                if (tz == NULL) {
                    PyThread_release_lock(tep_tz_lock);
                    Py_DECREF(off);
                    return NULL;
                }
                if (PyDict_SetItem(tep_tz_cache, off, tz) < 0) {
                    PyThread_release_lock(tep_tz_lock);
                    Py_DECREF(tz);
                    Py_DECREF(off);
                    return NULL;
                }
                Py_DECREF(tz); /* the dict holds the module reference */
            }
            PyThread_release_lock(tep_tz_lock);
            Py_DECREF(off);
            /* tz is borrowed from the append-only cache (no eviction
             * path exists), valid across thread scheduling */
            return PyDateTimeAPI->DateTime_FromDateAndTime(
                d.year, d.month, d.day, d.hour, d.minute, d.second,
                (int)(d.nanosecond / 1000), tz,
                PyDateTimeAPI->DateTimeType);
        }
    }
}
}

static PyObject *load_common(PyObject *obj, int strict) {
    const char *data = NULL;
    Py_ssize_t len = 0;
    if (PyUnicode_Check(obj)) {
        /* borrowed UTF-8, no copy: the str is the caller's argument
         * (alive for the whole call) and immutable, so the UTF-8 buffer
         * stays valid and unchanged across parse + materialization —
         * the engine only reads the input (key views point into it).
         * Lone surrogates raise UnicodeEncodeError here, as the old
         * str.encode("utf-8") in the Python wrapper did. This also
         * retires a latent dangling buffer: the old
         * PyUnicode_AsUTF8String copy was DECREF'd right after the
         * parse while the document's key views still pointed into it. */
        data = PyUnicode_AsUTF8AndSize(obj, &len);
        if (data == NULL) return NULL;
    } else if (PyBytes_Check(obj)) {
        /* immutable bytes, same borrow (unchanged behaviour) */
        data = PyBytes_AsString(obj);
        len = PyBytes_Size(obj);
    } else {
        PyErr_SetString(PyExc_TypeError, "loads() expects str or bytes");
        return NULL;
    }
    teptris_document *doc = NULL;
    teptris_options opts = {0};
    if (strict) opts.flags = TEPTRIS_OPT_STRICT_TOML_1_0;
    teptris_status st =
        teptris_parse(data, (size_t)len, strict ? &opts : NULL, &doc);
    if (st != TEPTRIS_OK) {
        /* e points into the document's memory: read everything needed
         * BEFORE teptris_document_free — the allocations between here
         * and the attribute writes can reuse the freed block (py3.9's
         * allocator surfaced this as line=0; 3.12 masked it) */
        const teptris_error *e = teptris_document_error(doc);
        size_t line = e->line, column = e->column;
        size_t span_start = e->start_offset, span_end = e->end_offset;
        PyObject *ex = PyObject_CallFunction(TomlDecodeError, "s", e->message);
        teptris_document_free(doc);
        if (ex) {
            PyObject_SetAttrString(ex, "line", PyLong_FromSize_t(line));
            PyObject_SetAttrString(ex, "column", PyLong_FromSize_t(column));
            PyObject_SetAttrString(ex, "span",
                Py_BuildValue("(nn)", span_start, span_end));
            PyErr_SetObject(TomlDecodeError, ex);
        }
        return NULL;
    }
    PyObject *out = obj_from_node(teptris_document_root(doc));
    teptris_document_free(doc);
    return out;
}

static PyObject *ext_load(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *obj;
    if (!PyArg_ParseTuple(args, "O", &obj)) return NULL;
    return load_common(obj, 0);
}

/* loads_mode(data, strict): strict=1 takes the engine's strict TOML 1.0
 * grammar mode (TEPTRIS_OPT_STRICT_TOML_1_0). The Python-level loads()
 * keyword wrapper routes here. */
static PyObject *ext_loads_mode(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *obj;
    int strict = 0;
    if (!PyArg_ParseTuple(args, "O|i", &obj, &strict)) return NULL;
    return load_common(obj, strict != 0);
}

/* -------------------------------------------------------------- batch -- *
 * loads_batch (#108 ask 3, the py twin of teptris-ruby's load_batch):
 * N documents through ONE teptris_parse_batch call. The caller's list
 * is read-only and its bytes objects stay referenced for the duration
 * of the call; scratch is one combined allocation. The first failing
 * document raises DecodeError with its line/column (all docs are
 * freed on that path). */

static PyObject *ext_loads_batch(PyObject *self, PyObject *docs) {
    (void)self;
    if (!PyList_Check(docs)) {
        PyErr_SetString(PyExc_TypeError, "loads_batch() expects a list");
        return NULL;
    }
    Py_ssize_t n = PyList_Size(docs);
    if (n == 0) return PyList_New(0);
    /* one combined scratch blob: data ptrs, lens, doc ptrs, statuses */
    size_t blob = (size_t)n * (sizeof(const char *) + sizeof(size_t) +
                               sizeof(teptris_document *) +
                               sizeof(teptris_status));
    char *scratch = (char *)PyMem_Malloc(blob);
    if (!scratch) return PyErr_NoMemory();
    const char **data = (const char **)scratch;
    size_t *lens = (size_t *)(scratch + (size_t)n * sizeof(const char *));
    teptris_document **docs_out =
        (teptris_document **)(scratch + (size_t)n * (sizeof(const char *) +
                                                    sizeof(size_t)));
    teptris_status *statuses =
        (teptris_status *)(scratch + (size_t)n *
                                       (sizeof(const char *) + sizeof(size_t) +
                                        sizeof(teptris_document *)));
    PyObject *bytes_list = PyList_New((Py_ssize_t)n);
    if (!bytes_list) { PyMem_Free(scratch); return NULL; }
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *item = PyList_GetItem(docs, i); /* borrowed */
        PyObject *bytes;
        if (PyUnicode_Check(item)) {
            bytes = PyUnicode_AsUTF8String(item);
            if (!bytes) {
                Py_DECREF(bytes_list);
                PyMem_Free(scratch);
                return NULL;
            }
        } else if (PyBytes_Check(item)) {
            bytes = item;
            Py_INCREF(bytes);
        } else {
            Py_DECREF(bytes_list);
            PyMem_Free(scratch);
            PyErr_SetString(PyExc_TypeError,
                            "loads_batch() expects str or bytes entries");
            return NULL;
        }
        if (PyList_SetItem(bytes_list, i, bytes) < 0) { /* steals */ PyMem_Free(scratch); return NULL; }
        data[i] = PyBytes_AsString(bytes);
        lens[i] = (size_t)PyBytes_Size(bytes);
    }
    teptris_status batch =
        teptris_parse_batch(data, lens, (size_t)n, NULL, docs_out, statuses);
    if (batch != TEPTRIS_OK) {
        Py_DECREF(bytes_list);
        PyMem_Free(scratch);
        if (batch == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
        PyErr_SetString(PyExc_RuntimeError, "batch parse failed");
        return NULL;
    }
    Py_ssize_t first_fail = -1;
    for (Py_ssize_t i = 0; i < n; i++) {
        if (statuses[i] != TEPTRIS_OK && first_fail == -1) first_fail = i;
    }
    if (first_fail != -1) {
        const teptris_error *e = teptris_document_error(docs_out[first_fail]);
        size_t line = e->line, column = e->column;
        PyObject *ex =
            PyObject_CallFunction(TomlDecodeError, "s", e->message);
        for (Py_ssize_t i = 0; i < n; i++) teptris_document_free(docs_out[i]);
        Py_DECREF(bytes_list);
        PyMem_Free(scratch);
        if (ex) {
            PyObject_SetAttrString(ex, "line", PyLong_FromSize_t(line));
            PyObject_SetAttrString(ex, "column", PyLong_FromSize_t(column));
            PyErr_SetObject(TomlDecodeError, ex);
        }
        return NULL;
    }
    PyObject *out = PyList_New((Py_ssize_t)n);
    if (!out) {
        for (Py_ssize_t i = 0; i < n; i++) teptris_document_free(docs_out[i]);
        Py_DECREF(bytes_list);
        PyMem_Free(scratch);
        return NULL;
    }
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *obj = obj_from_node(teptris_document_root(docs_out[i]));
        teptris_document_free(docs_out[i]);
        if (!obj || PyList_SetItem(out, i, obj) < 0) {
            /* SetItem steals on success; on failure obj is ours to
             * drop and the bail path frees the rest. */
            Py_XDECREF(obj);
            Py_DECREF(out);
            Py_DECREF(bytes_list);
            PyMem_Free(scratch);
            return NULL;
        }
    }
    Py_DECREF(bytes_list);
    PyMem_Free(scratch);
    return out;
}

/* --------------------------------------------------------------- lazy -- *
 * LazyNode (#79, Python twin of teptris-ruby's LazyValue): one
 * parse, host objects materialize along the paths actually accessed.
 *
 * Lifetime: every wrapper holds a strong ref to a `LazyOwner` that
 * owns the parsed document + the borrowed-bytes copy. `LazyNode` is
 * GC-tracked (tp_traverse) so the cycle collector breaks the
 * wrapper → owner edge if the user drops the only outer reference. */

typedef struct {
    PyObject_HEAD
    PyObject *owner;
    const teptris_node *node;
} LazyNode;

typedef struct {
    PyObject_HEAD
    teptris_document *doc;
    PyObject *input;
} LazyOwner;

static PyTypeObject *LazyNodeType = NULL, *LazyOwnerType = NULL;

static void lazy_node_dealloc(PyObject *self) {
    PyObject_GC_UnTrack(self);
    Py_XDECREF(((LazyNode *)self)->owner);
    PyObject_GC_Del(self);
}

static int lazy_node_traverse(PyObject *self, visitproc visit, void *arg) {
    Py_VISIT(((LazyNode *)self)->owner);
    return 0;
}

static int lazy_node_clear(PyObject *self) {
    Py_CLEAR(((LazyNode *)self)->owner);
    return 0;
}

static void lazy_owner_dealloc(PyObject *self) {
    LazyOwner *o = (LazyOwner *)self;
    if (o->doc != NULL) teptris_document_free(o->doc);
    Py_XDECREF(o->input);
    PyObject_GC_Del(self);
}

static int lazy_owner_traverse(PyObject *self, visitproc visit, void *arg) {
    Py_VISIT(((LazyOwner *)self)->input);
    return 0;
}

static int lazy_owner_clear(PyObject *self) {
    Py_CLEAR(((LazyOwner *)self)->input);
    return 0;
}

static PyObject *lazy_wrap(LazyOwner *owner, const teptris_node *n) {
    LazyNode *self = PyObject_GC_New(LazyNode, LazyNodeType);
    if (self == NULL) return NULL;
    Py_INCREF(owner);
    self->owner = (PyObject *)owner;
    self->node = n;
    PyObject_GC_Track(self);
    return (PyObject *)self;
}

static PyObject *lazy_kind(PyObject *self, PyObject *Py_UNUSED(ignored)) {
    PyObject *out;
    switch (teptris_node_kind(((LazyNode *)self)->node)) {
    case TEPTRIS_TABLE: out = PyUnicode_FromString("table"); break;
    case TEPTRIS_ARRAY: out = PyUnicode_FromString("array"); break;
    default: out = PyUnicode_FromString("scalar"); break;
    }
    return out;
}

static Py_ssize_t lazy_len_sq(PyObject *self) {
    const teptris_node *n = ((LazyNode *)self)->node;
    switch (teptris_node_kind(n)) {
    case TEPTRIS_TABLE:
        return (Py_ssize_t)teptris_node_table_length(n);
    case TEPTRIS_ARRAY:
        return (Py_ssize_t)teptris_node_array_length(n);
    default:
        PyErr_SetString(PyExc_TypeError, "scalar has no len()");
        return -1;
    }
}

static PyObject *lazy_value(PyObject *self, PyObject *Py_UNUSED(ignored)) {
    teptris_kind k = teptris_node_kind(((LazyNode *)self)->node);
    switch (k) {
    case TEPTRIS_TABLE:
    case TEPTRIS_ARRAY:
        PyErr_SetString(PyExc_TypeError,
                        "value() only on scalars; use [] for containers");
        return NULL;
    default:
        return obj_from_node(((LazyNode *)self)->node);
    }
}

static PyObject *lazy_subscript(PyObject *self, PyObject *key) {
    LazyNode *self_n = (LazyNode *)self;
    const teptris_node *n = self_n->node;
    const teptris_node *child = NULL;
    switch (teptris_node_kind(n)) {
    case TEPTRIS_TABLE: {
        if (!PyUnicode_Check(key)) {
            PyErr_SetString(PyExc_TypeError, "table key must be str");
            return NULL;
        }
        Py_ssize_t kl;
        const char *k = w_key_borrow(key, &kl);
        if (!k) return NULL;
        child = teptris_node_table_get(n, k, (size_t)kl);
        break;
    }
    case TEPTRIS_ARRAY: {
        Py_ssize_t len = (Py_ssize_t)teptris_node_array_length(n);
        Py_ssize_t i = PyNumber_AsSsize_t(key, PyExc_IndexError);
        if (i == -1 && PyErr_Occurred()) return NULL;
        if (i < 0) i += len;
        if (i < 0 || i >= len) {
            PyErr_SetString(PyExc_IndexError, "array index out of range");
            return NULL;
        }
        child = teptris_node_array_at(n, (size_t)i);
        break;
    }
    default:
        PyErr_SetString(PyExc_TypeError, "scalar is not subscriptable");
        return NULL;
    }
    if (child == NULL) {
        Py_RETURN_NONE;
    }
    return lazy_wrap((LazyOwner *)self_n->owner, child);
}

static PyObject *lazy_iter(PyObject *self) {
    LazyNode *self_n = (LazyNode *)self;
    const teptris_node *n = self_n->node;
    PyObject *list = PyList_New(0);
    if (list == NULL) return NULL;
    switch (teptris_node_kind(n)) {
    case TEPTRIS_TABLE: {
        size_t len = teptris_node_table_length(n);
        for (size_t i = 0; i < len; i++) {
            teptris_view key;
            const teptris_node *v = teptris_node_table_at(n, i, &key);
            PyObject *k = PyUnicode_DecodeUTF8(key.ptr, (Py_ssize_t)key.len, "replace");
            if (k == NULL) goto iter_fail;
            PyObject *wrapped = lazy_wrap((LazyOwner *)self_n->owner, v);
            if (wrapped == NULL) { Py_DECREF(k); goto iter_fail; }
            PyObject *pair = PyTuple_Pack(2, k, wrapped);
            Py_DECREF(k);
            Py_DECREF(wrapped);
            if (pair == NULL) goto iter_fail;
            if (PyList_Append(list, pair) < 0) { Py_DECREF(pair); goto iter_fail; }
            Py_DECREF(pair);
        }
        break;
    }
    case TEPTRIS_ARRAY: {
        size_t len = teptris_node_array_length(n);
        for (size_t i = 0; i < len; i++) {
            PyObject *wrapped = lazy_wrap(
                (LazyOwner *)self_n->owner, teptris_node_array_at(n, i));
            if (wrapped == NULL) goto iter_fail;
            if (PyList_Append(list, wrapped) < 0) {
                Py_DECREF(wrapped);
                goto iter_fail;
            }
            Py_DECREF(wrapped);
        }
        break;
    }
    default:
        PyErr_SetString(PyExc_TypeError, "scalar is not iterable");
        goto iter_fail;
    }
    {
        PyObject *it = PyObject_GetIter(list);
        Py_DECREF(list);
        return it;
    }
iter_fail:
    Py_DECREF(list);
    return NULL;
}

static PyObject *lazy_to_python(PyObject *self, PyObject *Py_UNUSED(ignored)) {
    return obj_from_node(((LazyNode *)self)->node);
}

static PyMethodDef LazyNode_methods[] = {
    {"kind",   lazy_kind,       METH_NOARGS, "Return 'table' | 'array' | 'scalar'."},
    {"value",  lazy_value,      METH_NOARGS, "Materialize a scalar (errors on containers)."},
    {"to_dict",lazy_to_python,  METH_NOARGS, "Eagerly flatten to nested dict/list (tables/arrays)."},
    {"to_list",lazy_to_python,  METH_NOARGS, "Alias of to_dict (root table or array)."},
    {NULL, NULL, 0, NULL}
};

static PyType_Slot LazyNode_slots[] = {
    {Py_tp_dealloc,  lazy_node_dealloc},
    {Py_tp_traverse, lazy_node_traverse},
    {Py_tp_clear,    lazy_node_clear},
    {Py_tp_methods,  LazyNode_methods},
    {Py_tp_getattro, (void *)PyObject_GenericGetAttr},
    {Py_tp_iter,     lazy_iter},
    {Py_sq_length,   lazy_len_sq},
    {Py_mp_subscript, lazy_subscript},
    {0, NULL}
};

static PyType_Spec LazyNode_spec = {
    "teptris._native.LazyNode",  /* name */
    sizeof(LazyNode),            /* basicsize */
    0,                           /* itemsize */
    Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    LazyNode_slots
};

static PyType_Slot LazyOwner_slots[] = {
    {Py_tp_dealloc,  lazy_owner_dealloc},
    {Py_tp_traverse, lazy_owner_traverse},
    {Py_tp_clear,    lazy_owner_clear},
    {0, NULL}
};

static PyType_Spec LazyOwner_spec = {
    "teptris._native.LazyOwner",
    sizeof(LazyOwner),
    0,
    Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    LazyOwner_slots
};

static PyObject *ext_lazy_load(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *obj;
    if (!PyArg_ParseTuple(args, "O", &obj)) return NULL;
    const char *data = NULL;
    Py_ssize_t len = 0;
    PyObject *bytes = NULL;
    if (PyUnicode_Check(obj)) {
        bytes = PyUnicode_AsUTF8String(obj);
        if (bytes == NULL) return NULL;
        data = PyBytes_AsString(bytes);
        len = PyBytes_Size(bytes);
    } else if (PyBytes_Check(obj)) {
        bytes = PyBytes_FromObject(obj);  /* own a copy */
        if (bytes == NULL) return NULL;
        data = PyBytes_AsString(bytes);
        len = PyBytes_Size(bytes);
    } else {
        PyErr_SetString(PyExc_TypeError, "loads_lazy() expects str or bytes");
        return NULL;
    }
    LazyOwner *owner =
        (LazyOwner *)PyObject_GC_New(LazyOwner, LazyOwnerType);
    if (owner == NULL) {
        Py_DECREF(bytes);
        return NULL;
    }
    owner->doc = NULL;
    owner->input = bytes;
    PyObject_GC_Track(owner); /* tracked even on the error path so
                               * PyObject_GC_Del is the correct free */
    teptris_status st = teptris_parse(data, (size_t)len, NULL, &owner->doc);
    if (st != TEPTRIS_OK) {
        const teptris_error *e = teptris_document_error(owner->doc);
        size_t line = e->line, column = e->column;
        PyObject *ex = PyObject_CallFunction(TomlDecodeError, "s", e->message);
        teptris_document_free(owner->doc);
        owner->doc = NULL; /* the owner's dealloc must not double-free */
        owner->input = NULL; /* transfer the bytes-ref ownership to the
                              * error path; Py_DECREF(owner) below will
                              * then NOT decref the bytes (avoiding UAF) */
        Py_DECREF(owner);
        Py_DECREF(bytes);
        if (ex != NULL) {
            PyObject_SetAttrString(ex, "line", PyLong_FromSize_t(line));
            PyObject_SetAttrString(ex, "column", PyLong_FromSize_t(column));
            PyErr_SetObject(TomlDecodeError, ex);
        }
        return NULL;
    }
    PyObject *root = lazy_wrap(owner, teptris_document_root(owner->doc));
    /* root holds the only owner ref; both are GC-tracked. The bytes
     * object is alive through owner->input. */
    return root;
}

/* ------------------------------------------------------------------ dump */

static int build_table(teptris_builder *b, PyObject *obj);

/* limited API: attribute reads only */
static PyObject *dt_tzinfo(PyObject *v) {
    return PyObject_GetAttrString(v, "tzinfo");
}

static int dump_check(teptris_status st) {
    if (st == TEPTRIS_OK) return 0;
    if (st == TEPTRIS_ERR_ALLOC) { PyErr_NoMemory(); return -1; }
    PyErr_SetString(PyExc_TypeError, teptris_status_string(st));
    return -1;
}

/* keyed scalar; key == NULL means array element */
static int put_scalar(teptris_builder *b, const char *key, size_t klen,
                      PyObject *v) {
    if (PyBool_Check(v)) {
        return dump_check(teptris_builder_put_boolean(b, key, klen,
                                                      v == Py_True));
    }
    if (PyLong_Check(v)) {
        long long i = PyLong_AsLongLong(v);
        if (i == -1 && PyErr_Occurred()) return -1;
        return dump_check(teptris_builder_put_integer(b, key, klen, i));
    }
    if (PyFloat_Check(v)) {
        return dump_check(teptris_builder_put_float(
            b, key, klen, PyFloat_AsDouble(v)));
    }
    if (PyUnicode_Check(v)) {
        Py_ssize_t vn;
        const char *vp = w_key_borrow(v, &vn);
        if (!vp) return -1;
        int rc = dump_check(
            teptris_builder_put_string(b, key, klen, vp, (size_t)vn));
        return rc;
    }
    /* datetime first: datetime subclasses date */
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_datetime)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        /* struct reads: no attribute crossings (utcoffset stays a
         * real call — it is Python-level by design) */
        dt.year = (int32_t)PyDateTime_GET_YEAR(v);
        dt.month = (uint8_t)PyDateTime_GET_MONTH(v);
        dt.day = (uint8_t)PyDateTime_GET_DAY(v);
        dt.hour = (uint8_t)PyDateTime_DATE_GET_HOUR(v);
        dt.minute = (uint8_t)PyDateTime_DATE_GET_MINUTE(v);
        dt.second = (uint8_t)PyDateTime_DATE_GET_SECOND(v);
        dt.nanosecond =
            (uint32_t)PyDateTime_DATE_GET_MICROSECOND(v) * 1000u;
        PyObject *tz = PyDateTime_DATE_GET_TZINFO(v); /* borrowed */
        if (tz == Py_None) {
            return dump_check(teptris_builder_put_datetime(
                b, key, klen, TEPTRIS_DATETIME_LOCAL, &dt));
        }
        PyObject *off = PyObject_CallMethod(tz, "utcoffset", "O", v);
        if (!off) return -1;
        if (off != Py_None && PyDelta_Check(off)) {
            dt.offset_seconds = PyDateTime_DELTA_GET_DAYS(off) * 86400 +
                                PyDateTime_DELTA_GET_SECONDS(off);
        }
        Py_DECREF(off);
        return dump_check(teptris_builder_put_datetime(
            b, key, klen, TEPTRIS_DATETIME_OFFSET, &dt));
    }
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_date)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        dt.year = (int32_t)PyDateTime_GET_YEAR(v);
        dt.month = (uint8_t)PyDateTime_GET_MONTH(v);
        dt.day = (uint8_t)PyDateTime_GET_DAY(v);
        return dump_check(teptris_builder_put_datetime(
            b, key, klen, TEPTRIS_DATE_LOCAL, &dt));
    }
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_time)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        dt.hour = (uint8_t)PyDateTime_TIME_GET_HOUR(v);
        dt.minute = (uint8_t)PyDateTime_TIME_GET_MINUTE(v);
        dt.second = (uint8_t)PyDateTime_TIME_GET_SECOND(v);
        dt.nanosecond =
            (uint32_t)PyDateTime_TIME_GET_MICROSECOND(v) * 1000u;
        return dump_check(teptris_builder_put_datetime(
            b, key, klen, TEPTRIS_TIME_LOCAL, &dt));
    }
    PyErr_Format(PyExc_TypeError, "cannot dump %.200R",
                 (PyObject *)Py_TYPE(v));
    return -1;
}

/* element position: dict -> table element, list -> nested array */
static int build_value(teptris_builder *b, PyObject *v) {
    if (Py_EnterRecursiveCall(" while dumping a value")) return -1;
    int rc;
    if (PyDict_Check(v)) {
        rc = dump_check(teptris_builder_open_table(b, NULL, 0));
        if (rc == 0) rc = build_table(b, v);
        if (rc == 0) rc = dump_check(teptris_builder_close(b));
    } else if (PyList_Check(v)) {
        rc = dump_check(teptris_builder_open_array(b, NULL, 0));
        Py_ssize_t n = PyList_Size(v);
        for (Py_ssize_t i = 0; rc == 0 && i < n; i++) {
            rc = build_value(b, PyList_GetItem(v, i));
        }
        if (rc == 0) rc = dump_check(teptris_builder_close(b));
    } else {
        rc = put_scalar(b, NULL, 0, v);
    }
    Py_LeaveRecursiveCall();
    return rc;
}

/* table position: keyed members */
static int build_table(teptris_builder *b, PyObject *obj) {
    if (Py_EnterRecursiveCall(" while dumping a table")) return -1;
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    int rc = 0;
    while (rc == 0 && PyDict_Next(obj, &pos, &k, &v)) {
        if (!PyUnicode_Check(k)) {
            PyErr_SetString(PyExc_TypeError, "keys must be strings");
            rc = -1;
            break;
        }
        Py_ssize_t klen_s;
        const char *ks = w_key_borrow(k, &klen_s);
        if (!ks) { rc = -1; break; }
        size_t klen = (size_t)klen_s;
        if (PyDict_Check(v)) {
            rc = dump_check(teptris_builder_open_table(b, ks, klen));
            if (rc == 0) rc = build_table(b, v);
            if (rc == 0) rc = dump_check(teptris_builder_close(b));
        } else if (PyList_Check(v)) {
            Py_ssize_t n = PyList_Size(v);
            bool all_dict = n > 0;
            for (Py_ssize_t i = 0; i < n; i++) {
                if (!PyDict_Check(PyList_GetItem(v, i))) {
                    all_dict = false;
                    break;
                }
            }
            rc = dump_check(all_dict
                ? teptris_builder_open_array(b, ks, klen)
                : teptris_builder_open_inline_array(b, ks, klen));
            for (Py_ssize_t i = 0; rc == 0 && i < n; i++) {
                rc = build_value(b, PyList_GetItem(v, i));
            }
            if (rc == 0) rc = dump_check(teptris_builder_close(b));
        } else {
            rc = put_scalar(b, ks, klen, v);
        }
    }
    Py_LeaveRecursiveCall();
    return rc;
}

static PyObject *dumps_with(PyObject *obj,
                             teptris_status (*emit)(const teptris_document *,
                                                    char **, size_t *)) {
    if (!PyDict_Check(obj)) {
        PyErr_SetString(PyExc_TypeError,
                        "dumps() expects a dict at the top level");
        return NULL;
    }
    teptris_builder *b = teptris_builder_new();
    if (!b) return PyErr_NoMemory();
    if (build_table(b, obj) < 0) {
        teptris_builder_free(b);
        return NULL;
    }
    teptris_document *doc = NULL;
    teptris_status st = teptris_builder_finish(b, &doc);
    if (st != TEPTRIS_OK) {
        teptris_builder_free(b);
        PyErr_SetString(PyExc_TypeError, teptris_status_string(st));
        return NULL;
    }
    char *buf = NULL;
    size_t len = 0;
    st = emit(doc, &buf, &len);
    teptris_document_free(doc);
    teptris_builder_free(b); /* finish() transferred (and freed) the doc */
    if (st != TEPTRIS_OK) return PyErr_NoMemory();
    PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)len, "strict");
    free(buf);
    return out;
}

/* ---------------- writer path (fused dumps, no DOM) ----------------
 * The dict walk encodes the writer op-stream directly: one pass over
 * the host objects, valid TOML out of teptris_writer_finish - the
 * builder DOM + document_emit round-trip is gone. Section ordering:
 * TOML forbids keys after a sub-table header, so a table's values
 * (scalars and inline arrays) encode before its section containers
 * (tables and AoTs); the walk defers the containers, keeping their
 * order, so each dict is visited once. */

typedef struct {
    uint8_t *p;
    size_t len, cap;
    int err; /* 1 = alloc failure; 2 = a key exceeds the writer op
                grammar's 255-byte cap -> dumps_writer falls back to
                the builder path */
    int heap; /* p was grown past the caller's stack buffer */
} obuf;

static void ob_reserve(obuf *b, size_t extra) {
    if (b->err) return;
    if (b->len + extra <= b->cap) return;
    size_t ncap = b->cap ? b->cap : 256;
    while (b->len + extra > ncap) ncap *= 2;
    uint8_t *np;
    if (b->heap) {
        np = PyMem_Realloc(b->p, ncap);
    } else {
        np = PyMem_Malloc(ncap);
        if (np && b->len) memcpy(np, b->p, b->len);
    }
    if (!np) { b->err = 1; return; }
    b->p = np;
    b->cap = ncap;
    b->heap = 1;
}

/* one capacity check + a raw span write per op: the per-byte ob_put
 * calls that built every op byte-by-byte were the encoder's whole
 * cost on the array-heavy shape (94k ints = one reserve each) */
static inline uint8_t *ob_take(obuf *b, size_t n) {
    if (b->err) return NULL;
    if (b->len + n > b->cap) {
        ob_reserve(b, n);
        if (b->err) return NULL;
    }
    uint8_t *q = b->p + b->len;
    b->len += n;
    return q;
}

static inline void wr_le32(uint8_t *q, uint32_t v) {
    q[0] = (uint8_t)v;
    q[1] = (uint8_t)(v >> 8);
    q[2] = (uint8_t)(v >> 16);
    q[3] = (uint8_t)(v >> 24);
}

static inline void wr_le64(uint8_t *q, uint64_t v) {
    for (int i = 0; i < 8; i++) q[i] = (uint8_t)(v >> (8 * i));
}

static inline void ob_byte(obuf *b, uint8_t c) {
    uint8_t *q = ob_take(b, 1);
    if (q) *q = c;
}

static void ob_key(obuf *b, const char *k, size_t klen) {
    /* the writer op grammar caps a key at 255 bytes (the length rides
     * in one byte): a longer key cannot be expressed in the op stream
     * -> mark the fallback to the builder path */
    if (klen > 255) {
        if (!b->err) b->err = 2;
        return;
    }
    uint8_t *q = ob_take(b, 2 + klen);
    if (!q) return;
    q[0] = 0x01;
    q[1] = (uint8_t)klen;
    if (klen) memcpy(q + 2, k, klen);
}

static void ob_dt(obuf *b, uint8_t kind, const teptris_datetime *dt) {
    uint8_t *o = ob_take(b, 27); /* 1 op + 1 kind + i64 year + 5 + u32 ns + i64 off */
    if (!o) return;
    o[0] = 0x07;
    o[1] = kind;
    int64_t yr = dt->year, off = dt->offset_seconds;
    uint64_t u;
    memcpy(&u, &yr, 8);
    wr_le64(o + 2, u);
    o[10] = dt->month;
    o[11] = dt->day;
    o[12] = dt->hour;
    o[13] = dt->minute;
    o[14] = dt->second;
    wr_le32(o + 15, dt->nanosecond);
    memcpy(&u, &off, 8);
    wr_le64(o + 19, u);
}

static int w_scalar(obuf *b, const char *key, size_t klen, PyObject *v) {
    /* array ELEMENTS carry no key op (writer grammar v0.3.11): the old
     * klen-0 marker now means a genuine empty key, and a stale pending
     * key inside an array trips the inline-element guard */
    if (key != NULL) {
        ob_key(b, key, klen);
    }
    if (PyBool_Check(v)) {
        ob_byte(b, v == Py_True ? 0x06 : 0x05);
        return 0;
    }
    if (PyLong_Check(v)) {
        long long i = PyLong_AsLongLong(v);
        if (i == -1 && PyErr_Occurred()) return -1;
        uint8_t *q = ob_take(b, 9);
        if (q) {
            q[0] = 0x03;
            int64_t sv = (int64_t)i;
            uint64_t u;
            memcpy(&u, &sv, 8);
            wr_le64(q + 1, u);
        }
        return 0;
    }
    if (PyFloat_Check(v)) {
        double d = PyFloat_AsDouble(v);
        if (d == -1.0 && PyErr_Occurred()) return -1;
        uint8_t *q = ob_take(b, 9);
        if (q) {
            q[0] = 0x04;
            uint64_t u;
            memcpy(&u, &d, 8);
            wr_le64(q + 1, u);
        }
        return 0;
    }
    if (PyUnicode_Check(v)) {
        Py_ssize_t n;
        const char *p = w_key_borrow(v, &n);
        if (!p) return -1;
        uint8_t *q = ob_take(b, 5 + (size_t)n);
        if (q) {
            q[0] = 0x02;
            wr_le32(q + 1, (uint32_t)n);
            if (n) memcpy(q + 5, p, (size_t)n);
        }
        return 0;
    }
    /* datetime first: datetime subclasses date - mirror put_scalar's
     * classification, emit the writer op instead of builder calls */
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_datetime)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        dt.year = (int32_t)PyDateTime_GET_YEAR(v);
        dt.month = (uint8_t)PyDateTime_GET_MONTH(v);
        dt.day = (uint8_t)PyDateTime_GET_DAY(v);
        dt.hour = (uint8_t)PyDateTime_DATE_GET_HOUR(v);
        dt.minute = (uint8_t)PyDateTime_DATE_GET_MINUTE(v);
        dt.second = (uint8_t)PyDateTime_DATE_GET_SECOND(v);
        dt.nanosecond =
            (uint32_t)PyDateTime_DATE_GET_MICROSECOND(v) * 1000u;
        PyObject *tz = PyDateTime_DATE_GET_TZINFO(v); /* borrowed */
        if (tz == Py_None) {
            ob_dt(b, 5, &dt); /* TEPTRIS_DATETIME_LOCAL */
            return 0;
        }
        PyObject *off = PyObject_CallMethod(tz, "utcoffset", "O", v);
        if (!off) return -1;
        if (off != Py_None && PyDelta_Check(off)) {
            dt.offset_seconds = PyDateTime_DELTA_GET_DAYS(off) * 86400 +
                                PyDateTime_DELTA_GET_SECONDS(off);
        }
        Py_DECREF(off);
        ob_dt(b, 4, &dt); /* TEPTRIS_DATETIME_OFFSET */
        return 0;
    }
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_date)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        dt.year = (int32_t)PyDateTime_GET_YEAR(v);
        dt.month = (uint8_t)PyDateTime_GET_MONTH(v);
        dt.day = (uint8_t)PyDateTime_GET_DAY(v);
        ob_dt(b, 6, &dt); /* TEPTRIS_DATE_LOCAL */
        return 0;
    }
    if (PyObject_TypeCheck(v, (PyTypeObject *)tep_dt_time)) {
        teptris_datetime dt;
        memset(&dt, 0, sizeof(dt));
        dt.hour = (uint8_t)PyDateTime_TIME_GET_HOUR(v);
        dt.minute = (uint8_t)PyDateTime_TIME_GET_MINUTE(v);
        dt.second = (uint8_t)PyDateTime_TIME_GET_SECOND(v);
        dt.nanosecond =
            (uint32_t)PyDateTime_TIME_GET_MICROSECOND(v) * 1000u;
        ob_dt(b, 7, &dt); /* TEPTRIS_TIME_LOCAL */
        return 0;
    }
    PyErr_Format(PyExc_TypeError, "cannot dump %.200R",
                 (PyObject *)Py_TYPE(v));
    return -1;
}

static int w_table_emit(obuf *b, PyObject *obj);

static int w_list(obuf *b, PyObject *v) {
    if (Py_EnterRecursiveCall(" while dumping a list")) return -1;
    Py_ssize_t n = PyList_Size(v);
    int rc = 0;
    for (Py_ssize_t i = 0; rc == 0 && i < n; i++) {
        PyObject *el = PyList_GetItem(v, i);
        if (PyDict_Check(el)) {
            ob_byte(b, 0x0B); /* inline table */
            rc = w_table_emit(b, el);
            if (rc == 0) ob_byte(b, 0x0C);
        } else if (PyList_Check(el)) {
            ob_byte(b, 0x09);
            rc = w_list(b, el);
            if (rc == 0) ob_byte(b, 0x0C);
        } else {
            rc = w_scalar(b, NULL, 0, el);
        }
    }
    Py_LeaveRecursiveCall();
    return rc;
}

/* an array of tables: a non-empty list whose elements are all dicts
 * (teptris-py#197 — only these are [[aot]] sections, emitted after the
 * table's values; every other list is an inline array value) */
static int w_is_aot(PyObject *v) {
    Py_ssize_t n = PyList_Size(v);
    if (n == 0) return 0;
    for (Py_ssize_t i = 0; i < n; i++) {
        if (!PyDict_Check(PyList_GetItem(v, i))) return 0;
    }
    return 1;
}

/* inline array value: [] -> EMPTY-ARRAY op, else BEGIN-ARRAY/CLOSE */
static int w_inline_array(obuf *b, PyObject *v) {
    if (Py_EnterRecursiveCall(" while dumping a container")) return -1;
    int rc = 0;
    if (PyList_Size(v) == 0) {
        ob_byte(b, 0x0E); /* empty array */
    } else {
        ob_byte(b, 0x09); /* inline array */
        rc = w_list(b, v);
        if (rc == 0) ob_byte(b, 0x0C);
    }
    Py_LeaveRecursiveCall();
    return rc;
}

/* section container: a table ({}) or an array of tables (a non-empty
 * list of dicts, classified by w_is_aot at the walk) */
static int w_section_value(obuf *b, PyObject *v) {
    if (Py_EnterRecursiveCall(" while dumping a container")) return -1;
    int rc = 0;
    if (PyDict_Check(v)) {
        ob_byte(b, 0x08);
        rc = w_table_emit(b, v);
        if (rc == 0) ob_byte(b, 0x0C);
    } else {
        Py_ssize_t n = PyList_Size(v);
        ob_byte(b, 0x0A); /* AOT */
        for (Py_ssize_t i = 0; rc == 0 && i < n; i++) {
            ob_byte(b, 0x08); /* element */
            rc = w_table_emit(b, PyList_GetItem(v, i));
            if (rc == 0) ob_byte(b, 0x0C);
        }
        ob_byte(b, 0x0C); /* close AOT */
    }
    Py_LeaveRecursiveCall();
    return rc;
}

/* A table's values emit before its section containers (once a section
 * is open a root-level array op is TEPTRIS_ERR_STATE; teptris-py#197,
 * mirroring teptris-rs's enc_table_scalars). The single walk defers
 * table / AoT entries with owned references; most tables hold few
 * containers, so the first slots live on the stack. */
#define W_DEFER_STACK 8

typedef struct {
    PyObject *key, *val;
} wdefer_pair;

typedef struct {
    wdefer_pair s[W_DEFER_STACK];
    wdefer_pair *p;
    Py_ssize_t n, cap;
} wdefer;

static void wdefer_init(wdefer *d) {
    d->p = NULL;
    d->n = 0;
    d->cap = W_DEFER_STACK;
}

static int wdefer_push(wdefer *d, PyObject *k, PyObject *v) {
    if (d->n == d->cap) {
        Py_ssize_t ncap = d->cap * 2;
        wdefer_pair *np = d->p
            ? PyMem_Realloc(d->p, sizeof(wdefer_pair) * (size_t)ncap)
            : PyMem_Malloc(sizeof(wdefer_pair) * (size_t)ncap);
        if (!np) { PyErr_NoMemory(); return -1; }
        if (!d->p) memcpy(np, d->s, sizeof(wdefer_pair) * (size_t)d->n);
        d->p = np;
        d->cap = ncap;
    }
    wdefer_pair *e = d->p ? &d->p[d->n] : &d->s[d->n];
    e->key = Py_NewRef(k);
    e->val = Py_NewRef(v);
    d->n++;
    return 0;
}

static void wdefer_clear(wdefer *d) {
    for (Py_ssize_t i = 0; i < d->n; i++) {
        wdefer_pair *e = d->p ? &d->p[i] : &d->s[i];
        Py_DECREF(e->key);
        Py_DECREF(e->val);
    }
    if (d->p) PyMem_Free(d->p);
}

/* one walk per table: its values in insertion order, then its section
 * containers in insertion order */
static int w_table_emit(obuf *b, PyObject *obj) {
    if (Py_EnterRecursiveCall(" while dumping a table")) return -1;
    wdefer d;
    wdefer_init(&d);
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    int rc = 0;
    while (rc == 0 && PyDict_Next(obj, &pos, &k, &v)) {
        if (!PyUnicode_Check(k)) {
            PyErr_SetString(PyExc_TypeError, "keys must be strings");
            rc = -1;
            break;
        }
        if (PyDict_Check(v)) {
            rc = wdefer_push(&d, k, v);
            continue;
        }
        if (PyList_Check(v)) {
            if (w_is_aot(v)) {
                rc = wdefer_push(&d, k, v);
                continue;
            }
            Py_ssize_t klen;
            const char *ks = w_key_borrow(k, &klen);
            if (!ks) { rc = -1; break; }
            ob_key(b, ks, (size_t)klen);
            rc = w_inline_array(b, v);
            continue;
        }
        Py_ssize_t klen;
        const char *ks = w_key_borrow(k, &klen);
        if (!ks) { rc = -1; break; }
        rc = w_scalar(b, ks, (size_t)klen, v);
    }
    for (Py_ssize_t i = 0; rc == 0 && i < d.n; i++) {
        wdefer_pair *e = d.p ? &d.p[i] : &d.s[i];
        Py_ssize_t klen;
        const char *ks = w_key_borrow(e->key, &klen);
        if (!ks) { rc = -1; break; }
        ob_key(b, ks, (size_t)klen);
        rc = w_section_value(b, e->val);
    }
    wdefer_clear(&d);
    Py_LeaveRecursiveCall();
    return rc;
}

static PyObject *dumps_writer(PyObject *obj) {
    if (!PyDict_Check(obj)) {
        PyErr_SetString(PyExc_TypeError,
                        "dumps() expects a dict at the top level");
        return NULL;
    }
    /* small documents encode into a stack buffer: no op-buffer heap
     * round-trip per call; larger ones spill to the heap and grow */
    uint8_t stack_ops[512];
    obuf b = {stack_ops, 0, sizeof(stack_ops), 0, 0};
    int rc = w_table_emit(&b, obj);
    if (rc == 0 && b.err == 2) {
        /* a key over the writer's 255-byte op cap: the builder +
         * document_emit path has no such cap (the teptris-rs dump
         * fallback) */
        if (b.heap) PyMem_Free(b.p);
        return dumps_with(obj, teptris_document_emit);
    }
    if (rc == 0 && b.err) {
        if (b.heap) PyMem_Free(b.p);
        return PyErr_NoMemory();
    }
    if (rc == 0) {
        ob_byte(&b, 0x00); /* END */
        teptris_writer *w = teptris_writer_new();
        if (!w) {
            if (b.heap) PyMem_Free(b.p);
            return PyErr_NoMemory();
        }
        teptris_status st = teptris_writer_feed(w, b.p, b.len);
        char *buf = NULL;
        size_t len = 0;
        if (st == TEPTRIS_OK) st = teptris_writer_finish(w, &buf, &len);
        teptris_writer_free(w);
        if (b.heap) PyMem_Free(b.p);
        if (st != TEPTRIS_OK) {
            PyErr_SetString(PyExc_TypeError, teptris_status_string(st));
            return NULL;
        }
        PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)len, "strict");
        free(buf);
        return out;
    }
    if (b.heap) PyMem_Free(b.p);
    return NULL;
}

static PyObject *dumps_one(PyObject *obj) {
    PyObject *out = dumps_writer(obj); /* fused writer path: no DOM */
    if (out != NULL || !PyErr_ExceptionMatches(PyExc_RecursionError)) {
        return out;
    }
    /* name the engine's 512 ceiling: the C walk raises Python's bare
     * RecursionError, which reads as a host bug rather than a
     * document shape (ruby's binding names it the same way) */
    PyObject *cause;
#if PY_VERSION_HEX >= 0x030C0000
    cause = PyErr_GetRaisedException(); /* steals */
#else
    PyObject *ptype = NULL, *ptraceback = NULL;
    PyErr_Fetch(&ptype, &cause, &ptraceback);
    PyErr_NormalizeException(&ptype, &cause, &ptraceback);
    if (cause != NULL && ptraceback != NULL &&
        PyException_SetTraceback(cause, ptraceback) < 0) {
        PyErr_Clear();
    }
    Py_XDECREF(ptype);
    Py_XDECREF(ptraceback);
#endif
    PyObject *exc = PyObject_CallFunction(
        PyExc_ValueError, "s",
        "nesting too deep (> 512; the value's nesting exceeds the "
        "engine ceiling)");
    if (exc == NULL) {
        Py_XDECREF(cause);
        return NULL;
    }
    if (cause != NULL) {
        Py_INCREF(cause);
        PyException_SetCause(exc, cause);   /* steals */
        PyException_SetContext(exc, cause); /* steals */
    }
    PyErr_SetObject(PyExc_ValueError, exc);
    Py_DECREF(exc);
    return NULL;
}

/* METH_FASTCALL | METH_KEYWORDS: dumps(obj) skips the wrapper frame
 * and the args tuple on the hot path; keyword calls (dumps(obj=...))
 * keep the Python signature's errors and meaning. */
static PyObject *ext_dumps(PyObject *self, PyObject *const *args,
                           Py_ssize_t nargs, PyObject *kwnames) {
    (void)self;
    PyObject *obj;
    Py_ssize_t nkw = kwnames == NULL ? 0 : PyTuple_GET_SIZE(kwnames);
    if (nkw == 0) {
        if (nargs == 0) {
            PyErr_SetString(PyExc_TypeError,
                            "dumps() missing 1 required positional "
                            "argument: 'obj'");
            return NULL;
        }
        if (nargs != 1) {
            PyErr_Format(PyExc_TypeError,
                         "dumps() takes 1 positional argument but %zd "
                         "were given", nargs);
            return NULL;
        }
        obj = args[0];
    } else {
        PyObject *kw0 = PyTuple_GET_ITEM(kwnames, 0);
        if (PyUnicode_CompareWithASCIIString(kw0, "obj") != 0) {
            PyErr_Format(PyExc_TypeError,
                         "dumps() got an unexpected keyword argument '%U'",
                         kw0);
            return NULL;
        }
        if (nargs > 0) {
            PyErr_SetString(PyExc_TypeError,
                            "dumps() got multiple values for argument "
                            "'obj'");
            return NULL;
        }
        if (nkw != 1) {
            PyObject *kw1 = PyTuple_GET_ITEM(kwnames, 1);
            PyErr_Format(PyExc_TypeError,
                         "dumps() got an unexpected keyword argument '%U'",
                         kw1);
            return NULL;
        }
        obj = args[0];
    }
    return dumps_one(obj);
}

/* Natural JSON (engine 0.3.0): real numbers, booleans, RFC 3339
 * datetime strings — the mappings dumps_json_natural documents.
 * Non-finite floats become null. */
static PyObject *ext_dumps_json_natural(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *obj;
    if (!PyArg_ParseTuple(args, "O", &obj)) return NULL;
    return dumps_with(obj, teptris_document_emit_json_natural);
}

static PyObject *ext_version(PyObject *self, PyObject *ignored) {
    (void)self; (void)ignored;
    return PyUnicode_FromString(teptris_version_string());
}

/* Format-preserving edit: rewrite exactly the value bytes of one
 * key = value line; every other byte of the source survives. */
static PyObject *ext_edit(PyObject *self, PyObject *args) {
    (void)self;
    const char *src;
    Py_ssize_t src_len;
    const char *keypath;
    const char *replacement;
    if (!PyArg_ParseTuple(args, "s#ss:edit", &src, &src_len, &keypath,
                          &replacement)) {
        return NULL;
    }
    char *buf = NULL;
    size_t out_len = 0;
    teptris_status st = teptris_edit_scalar(src, (size_t)src_len, keypath,
                                            replacement, &buf, &out_len);
    if (st != TEPTRIS_OK) {
        if (buf != NULL) {
            free(buf);
        }
        PyErr_SetString(PyExc_ValueError,
                        (st == TEPTRIS_ERR_STATE)
                            ? "edit: key not found"
                            : "edit: malformed key path or replacement");
        return NULL;
    }
    PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)out_len, NULL);
    free(buf);
    return out;
}


/* ----------------------------------------------------------- plan -- *
 * Descriptor mode — the py twin of teptris-ruby's Teptris::Descriptor
 * (teptris#46): compile a plan tree once, then materialize a TOML
 * document against it in ONE native pass; unplanned keys are never
 * materialized. plan_build takes the flattened spec (rows: list of
 * [name, kind, sub]; first_row: plan_count+1 offsets) and returns an
 * opaque capsule; plan_emit walks one document against it. */

static void plan_capsule_destructor(PyObject *cap) {
    teptris_plan *p =
        (teptris_plan *)PyCapsule_GetPointer(cap, "teptris.plan");
    if (p) teptris_plan_free(p);
}

static PyObject *ext_plan_build(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *rows, *first_row;
    if (!PyArg_ParseTuple(args, "OO", &rows, &first_row)) return NULL;
    if (!PyList_Check(rows) || !PyList_Check(first_row)) {
        PyErr_SetString(PyExc_TypeError, "plan_build expects two lists");
        return NULL;
    }
    Py_ssize_t nrows = PyList_Size(rows);
    Py_ssize_t nplans = PyList_Size(first_row) - 1;
    if (nplans < 1 || nrows < 1) {
        PyErr_SetString(TomlDecodeError, "plan needs >= 1 plan and >= 1 row");
        return NULL;
    }
    teptris_plan_row *crows = calloc((size_t)nrows, sizeof(*crows));
    /* (nplans+1) entries — the ruby port's byte-sized-malloc lesson */
    uint32_t *cfirst = malloc(((size_t)nplans + 1) * sizeof(*cfirst));
    if (!crows || !cfirst) {
        free(crows);
        free(cfirst);
        return PyErr_NoMemory();
    }
    for (Py_ssize_t i = 0; i < nrows; i++) {
        PyObject *row = PyList_GetItem(rows, i); /* borrowed */
        if (!PyList_Check(row) || PyList_Size(row) < 3) {
            goto bad_row;
        }
        /* the plan-name copy is strdup'd into the C row */
        PyObject *name = PyList_GetItem(row, 0);
        if (!PyUnicode_Check(name)) goto bad_row;
        PyObject *name_utf8 = PyUnicode_AsUTF8String(name);
        if (!name_utf8) goto bad_row;
        crows[i].name = strdup(PyBytes_AsString(name_utf8));
        Py_DECREF(name_utf8);
        unsigned long kind = PyLong_AsUnsignedLong(PyList_GetItem(row, 1));
        unsigned long sub = PyLong_AsUnsignedLong(PyList_GetItem(row, 2));
        if (PyErr_Occurred()) goto bad_row;
        crows[i].kind = (uint8_t)kind;
        crows[i].sub = (uint32_t)sub;
        continue;
    bad_row:
        for (Py_ssize_t j = 0; j < i; j++) free((void *)crows[j].name);
        free(crows);
        free(cfirst);
        PyErr_SetString(PyExc_TypeError,
                        "each plan row is [name, kind, sub]");
        return NULL;
    }
    for (Py_ssize_t i = 0; i <= nplans; i++) {
        unsigned long v = PyLong_AsUnsignedLong(
            PyList_GetItem(first_row, i));
        if (PyErr_Occurred()) {
            for (Py_ssize_t j = 0; j < nrows; j++)
                free((void *)crows[j].name);
            free(crows);
            free(cfirst);
            return NULL;
        }
        cfirst[i] = (uint32_t)v;
    }
    teptris_plan_spec spec = {TEPTRIS_PLAN_ABI_VERSION, (uint32_t)nplans,
                              crows, cfirst};
    teptris_status st;
    teptris_plan *plan = teptris_plan_build(&spec, &st);
    for (Py_ssize_t j = 0; j < nrows; j++) free((void *)crows[j].name);
    free(crows);
    free(cfirst);
    if (plan == NULL) {
        PyErr_Format(TomlDecodeError, "invalid plan spec (status %d)",
                     (int)st);
        return NULL;
    }
    return PyCapsule_New(plan, "teptris.plan", plan_capsule_destructor);
}

/* One scalar from a plan result. Datetimes go through the cached
 * datetime classes (limited-API safe — no PyDateTimeAPI struct use,
 * mirroring obj_from_node's generic branch). */
static PyObject *plan_scalar(const teptris_plan_result *res, uint32_t row) {
    switch (teptris_plan_result_value_kind_at(res, row)) {
    case TEPTRIS_STRING: {
        teptris_view s;
        if (teptris_plan_result_string_at(res, row, &s) != TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyUnicode_DecodeUTF8(s.ptr, (Py_ssize_t)s.len, "replace");
    }
    case TEPTRIS_INTEGER: {
        int64_t v = 0;
        if (teptris_plan_result_integer_at(res, row, &v) != TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyLong_FromLongLong(v);
    }
    case TEPTRIS_FLOAT: {
        double v = 0;
        if (teptris_plan_result_float_at(res, row, &v) != TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyFloat_FromDouble(v);
    }
    case TEPTRIS_BOOLEAN: {
        bool v = false;
        if (teptris_plan_result_boolean_at(res, row, &v) != TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyBool_FromLong(v ? 1 : 0);
    }
    default: {
        teptris_datetime d;
        if (teptris_plan_result_datetime_at(res, row, &d) != TEPTRIS_OK)
            Py_RETURN_NONE;
        uint8_t vk = teptris_plan_result_value_kind_at(res, row);
        PyObject *r = NULL;
        if (vk == TEPTRIS_DATE_LOCAL) {
            r = PyObject_CallFunction(tep_dt_date, "lll",
                                      (long)d.year, (long)d.month,
                                      (long)d.day);
        } else if (vk == TEPTRIS_TIME_LOCAL) {
            r = PyObject_CallFunction(tep_dt_time, "llll",
                                      (long)d.hour, (long)d.minute,
                                      (long)d.second,
                                      (long)(d.nanosecond / 1000));
        } else {
            PyObject *y = PyLong_FromLong(d.year);
            PyObject *mo = PyLong_FromLong(d.month);
            PyObject *dy = PyLong_FromLong(d.day);
            PyObject *h = PyLong_FromLong(d.hour);
            PyObject *mi = PyLong_FromLong(d.minute);
            PyObject *s = PyLong_FromLong(d.second);
            PyObject *us =
                PyLong_FromLong((long)(d.nanosecond / 1000));
            if (vk == TEPTRIS_DATETIME_LOCAL) {
                r = PyObject_CallFunctionObjArgs(
                    tep_dt_datetime, y, mo, dy, h, mi, s, us, NULL);
            } else { /* DATETIME_OFFSET */
                /* the offset delta: built via the cached timedelta
                 * class (one shared tz object per offset) */
                PyObject *delta =
                    PyObject_CallFunction(tep_dt_timedelta, "iii",
                                          0, (int)d.offset_seconds, 0);
                PyObject *tz = delta
                    ? PyObject_CallFunctionObjArgs(tep_dt_timezone,
                                                   delta, NULL)
                    : NULL;
                Py_XDECREF(delta);
                if (tz) {
                    r = PyObject_CallFunctionObjArgs(
                        tep_dt_datetime, y, mo, dy, h, mi, s, us, tz,
                        NULL);
                    Py_DECREF(tz);
                }
            }
            Py_XDECREF(y); Py_XDECREF(mo); Py_XDECREF(dy);
            Py_XDECREF(h); Py_XDECREF(mi); Py_XDECREF(s);
            Py_XDECREF(us);
        }
        return r;
    }
    }
}

/* Element accessors for COLLECTION rows — element-indexed, distinct
 * from the row-level accessors in plan_scalar. */
static PyObject *plan_elem_scalar(const teptris_plan_result *res,
                                  uint32_t row, uint32_t j) {
    switch (teptris_plan_result_array_value_kind_at(res, row, j)) {
    case TEPTRIS_STRING: {
        teptris_view s;
        if (teptris_plan_result_array_string_at(res, row, j, &s) !=
            TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyUnicode_DecodeUTF8(s.ptr, (Py_ssize_t)s.len, "replace");
    }
    case TEPTRIS_INTEGER: {
        int64_t v = 0;
        if (teptris_plan_result_array_integer_at(res, row, j, &v) !=
            TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyLong_FromLongLong(v);
    }
    case TEPTRIS_FLOAT: {
        double v = 0;
        if (teptris_plan_result_array_float_at(res, row, j, &v) !=
            TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyFloat_FromDouble(v);
    }
    case TEPTRIS_BOOLEAN: {
        bool v = false;
        if (teptris_plan_result_array_boolean_at(res, row, j, &v) !=
            TEPTRIS_OK)
            Py_RETURN_NONE;
        return PyBool_FromLong(v ? 1 : 0);
    }
    default: {
        teptris_datetime d;
        if (teptris_plan_result_array_datetime_at(res, row, j, &d) !=
            TEPTRIS_OK)
            Py_RETURN_NONE;
        uint8_t vk =
            teptris_plan_result_array_value_kind_at(res, row, j);
        PyObject *r = NULL;
        if (vk == TEPTRIS_DATE_LOCAL) {
            r = PyObject_CallFunction(tep_dt_date, "lll",
                                      (long)d.year, (long)d.month,
                                      (long)d.day);
        } else if (vk == TEPTRIS_TIME_LOCAL) {
            r = PyObject_CallFunction(tep_dt_time, "llll",
                                      (long)d.hour, (long)d.minute,
                                      (long)d.second,
                                      (long)(d.nanosecond / 1000));
        } else {
            PyObject *y = PyLong_FromLong(d.year);
            PyObject *mo = PyLong_FromLong(d.month);
            PyObject *dy = PyLong_FromLong(d.day);
            PyObject *h = PyLong_FromLong(d.hour);
            PyObject *mi = PyLong_FromLong(d.minute);
            PyObject *s = PyLong_FromLong(d.second);
            PyObject *us =
                PyLong_FromLong((long)(d.nanosecond / 1000));
            if (vk == TEPTRIS_DATETIME_LOCAL) {
                r = PyObject_CallFunctionObjArgs(
                    tep_dt_datetime, y, mo, dy, h, mi, s, us, NULL);
            } else { /* DATETIME_OFFSET */
                /* the offset delta: built via the cached timedelta
                 * class (one shared tz object per offset) */
                PyObject *delta =
                    PyObject_CallFunction(tep_dt_timedelta, "iii",
                                          0, (int)d.offset_seconds, 0);
                PyObject *tz = delta
                    ? PyObject_CallFunctionObjArgs(tep_dt_timezone,
                                                   delta, NULL)
                    : NULL;
                Py_XDECREF(delta);
                if (tz) {
                    r = PyObject_CallFunctionObjArgs(
                        tep_dt_datetime, y, mo, dy, h, mi, s, us, tz,
                        NULL);
                    Py_DECREF(tz);
                }
            }
            Py_XDECREF(y); Py_XDECREF(mo); Py_XDECREF(dy);
            Py_XDECREF(h); Py_XDECREF(mi); Py_XDECREF(s);
            Py_XDECREF(us);
        }
        return r;
    }
    }
}

/* Recursive assembly: one dict per plan. Array-of-tables entries and
 * NESTED rows recurse with borrowed views (freed here, per the plan.h
 * view contract); RAW rows convert through obj_from_node. */
static PyObject *plan_asm(const teptris_plan *p,
                          const teptris_plan_result *res,
                          uint32_t plan_idx) {
    uint32_t n = teptris_plan_row_count(p, plan_idx);
    PyObject *h = PyDict_New();
    if (!h) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        PyObject *k = PyUnicode_FromString(
            teptris_plan_row_name_at(p, plan_idx, i));
        if (!k) { Py_DECREF(h); return NULL; }
        PyObject *val = NULL;
        switch (teptris_plan_result_kind_at(res, i)) {
        case TEPTRIS_PLAN_SCALAR_RESULT:
            val = plan_scalar(res, i);
            break;
        case TEPTRIS_PLAN_ARRAY: {
            uint32_t alen = teptris_plan_result_array_len_at(res, i);
            val = PyList_New((Py_ssize_t)alen);
            if (!val) break;
            for (uint32_t j = 0; j < alen; j++) {
                PyObject *ev = NULL;
                if (teptris_plan_result_array_kind_at(res, i, j) ==
                    TEPTRIS_PLAN_TABLE) {
                    teptris_plan_result *sub =
                        teptris_plan_result_array_entry_at(res, i, j);
                    if (sub != NULL) {
                        ev = plan_asm(
                            p, sub,
                            teptris_plan_row_sub_at(p, plan_idx, i));
                        teptris_plan_result_view_free(sub);
                    }
                } else {
                    ev = plan_elem_scalar(res, i, j);
                }
                if (!ev) { Py_DECREF(val); val = NULL; break; }
                Py_INCREF(ev);
                if (PyList_SetItem(val, (Py_ssize_t)j, ev) < 0) {
                    Py_DECREF(ev);
                    Py_DECREF(val);
                    val = NULL;
                    break;
                }
            }
            break;
        }
        case TEPTRIS_PLAN_TABLE: {
            teptris_plan_result *sub =
                teptris_plan_result_row_view(res, i);
            if (sub != NULL) {
                val = plan_asm(p, sub,
                               teptris_plan_row_sub_at(p, plan_idx, i));
                teptris_plan_result_view_free(sub);
            }
            break;
        }
        case TEPTRIS_PLAN_RAW_RESULT: {
            const teptris_node *raw =
                teptris_plan_result_raw_at(res, i);
            if (raw != NULL) val = obj_from_node(raw);
            break;
        }
        default:
            break; /* MISSING -> None */
        }
        if (!val) {
            val = Py_None;
            Py_INCREF(val);
        }
        int rc = PyDict_SetItem(h, k, val);
        Py_DECREF(k);
        Py_DECREF(val);
        if (rc < 0) { Py_DECREF(h); return NULL; }
    }
    return h;
}

static PyObject *ext_plan_emit(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *obj;
    if (!PyArg_ParseTuple(args, "OO", &cap, &obj)) return NULL;
    teptris_plan *plan =
        (teptris_plan *)PyCapsule_GetPointer(cap, "teptris.plan");
    if (!plan) return NULL;
    const char *data = NULL;
    Py_ssize_t len = 0;
    if (PyUnicode_Check(obj)) {
        /* borrowed UTF-8 (see load_common): immutable, argument-alive,
         * no copy — and the document's key views stay valid across the
         * walk */
        data = PyUnicode_AsUTF8AndSize(obj, &len);
        if (data == NULL) return NULL;
    } else if (PyBytes_Check(obj)) {
        data = PyBytes_AsString(obj);
        len = PyBytes_Size(obj);
    } else {
        PyErr_SetString(PyExc_TypeError,
                        "plan_emit expects str or bytes");
        return NULL;
    }
    teptris_document *doc = NULL;
    teptris_status st = teptris_parse(data, (size_t)len, NULL, &doc);
    if (st != TEPTRIS_OK) {
        /* read e BEFORE the free — it points into the document */
        const teptris_error *e = teptris_document_error(doc);
        size_t line = e->line, column = e->column;
        PyObject *ex =
            PyObject_CallFunction(TomlDecodeError, "s", e->message);
        teptris_document_free(doc);
        if (ex) {
            PyObject_SetAttrString(ex, "line", PyLong_FromSize_t(line));
            PyObject_SetAttrString(ex, "column",
                                   PyLong_FromSize_t(column));
            PyErr_SetObject(TomlDecodeError, ex);
        }
        return NULL;
    }
    teptris_plan_result *res =
        teptris_plan_walk(plan, teptris_document_root(doc), &st);
    if (res == NULL) {
        teptris_document_free(doc);
        PyErr_SetString(TomlDecodeError, "plan walk failed");
        return NULL;
    }
    PyObject *out = plan_asm(plan, res, 0);
    teptris_plan_result_free(res);
    teptris_document_free(doc);
    return out;
}

/* ---------------- native-doc API: the retained DOM ----------------
 * loads_doc parses straight into an engine document held behind a
 * PyCapsule; dumps_doc serializes that document with the C emitter
 * (264-768 MB/s) - no Python objects are materialized on either side.
 * The roundtrip dumps_doc(loads_doc(s)) runs at pure C speed. The
 * capsule destructor owns the document; a doc cannot outlive its
 * capsule. */

/* the doc's keys/values are views into its parse input - the capsule
 * owns BOTH the document and a private copy of the input. `cst_ready`
 * records that the CST mutators have attached the engine's concrete
 * syntax tree (see doc_ensure_cst). */
typedef struct {
    teptris_document *doc;
    char *input;
    int cst_ready;
} held_doc;

static void doc_capsule_destructor(PyObject *cap) {
    held_doc *h =
        (held_doc *)PyCapsule_GetPointer(cap, "teptris.document");
    if (h != NULL) {
        if (h->doc != NULL) teptris_document_free(h->doc);
        free(h->input);
        free(h);
    }
}

static PyObject *ext_loads_doc(PyObject *self, PyObject *args) {
    (void)self;
    const char *data;
    Py_ssize_t len;
    if (!PyArg_ParseTuple(args, "y#", &data, &len)) return NULL;
    held_doc *h = malloc(sizeof(*h));
    if (h == NULL) return PyErr_NoMemory();
    h->input = malloc((size_t)len);
    if (h->input == NULL) {
        free(h);
        return PyErr_NoMemory();
    }
    memcpy(h->input, data, (size_t)len);
    h->doc = NULL;
    h->cst_ready = 0;
    teptris_status st = teptris_parse(h->input, (size_t)len, NULL, &h->doc);
    if (st != TEPTRIS_OK || h->doc == NULL) {
        if (h->doc != NULL) {
            /* e points into the document's memory: read everything
             * needed before teptris_document_free (the load_common
             * ordering) so the Python layer can re-raise it as
             * TOMLDecodeError with line/column/span, like loads() */
            const teptris_error *e = teptris_document_error(h->doc);
            size_t line = e->line, column = e->column;
            size_t span_start = e->start_offset, span_end = e->end_offset;
            PyObject *ex = PyObject_CallFunction(TomlDecodeError, "s",
                                                 e->message);
            teptris_document_free(h->doc);
            if (ex != NULL) {
                PyObject *iv = PyLong_FromSize_t(line);
                if (iv != NULL) {
                    PyObject_SetAttrString(ex, "line", iv);
                    Py_DECREF(iv);
                }
                iv = PyLong_FromSize_t(column);
                if (iv != NULL) {
                    PyObject_SetAttrString(ex, "column", iv);
                    Py_DECREF(iv);
                }
                PyObject *sp = Py_BuildValue("(nn)", span_start, span_end);
                if (sp != NULL) {
                    PyObject_SetAttrString(ex, "span", sp);
                    Py_DECREF(sp);
                }
                if (!PyErr_Occurred()) {
                    PyErr_SetObject(TomlDecodeError, ex);
                }
                Py_DECREF(ex);
            }
        } else {
            PyErr_NoMemory();
        }
        free(h->input);
        free(h);
        return NULL;
    }
    PyObject *cap = PyCapsule_New(h, "teptris.document",
                                  doc_capsule_destructor);
    if (cap == NULL) {
        teptris_document_free(h->doc);
        free(h->input);
        free(h);
        return NULL;
    }
    return cap;
}

static PyObject *ext_dumps_doc(PyObject *self, PyObject *cap) {
    (void)self;
    held_doc *h = (held_doc *)PyCapsule_GetPointer(cap, "teptris.document");
    if (h == NULL || h->doc == NULL) {
        PyErr_SetString(PyExc_TypeError,
                        "dumps_doc() expects a loads_doc() document");
        return NULL;
    }
    teptris_document *doc = h->doc;
    char *buf = NULL;
    size_t len = 0;
    teptris_status st = teptris_document_emit(doc, &buf, &len);
    if (st != TEPTRIS_OK) return PyErr_NoMemory();
    PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)len, "strict");
    free(buf);
    return out;
}

/* ---------- engine 0.3.40+ tooling: source map, diagnostics, CST ----------
 * The retained document (loads_doc capsule) also carries the engine's
 * statement source map (teptris#250) and the multi-error recovery pass
 * (teptris#249) — both engine 0.3.40 — plus the CST format-preserving
 * mutation path (teptris#252, engine 0.3.41). The Python layer
 * (teptris.document) wraps these into Doc / Span / Diagnostic and
 * exposes validate(). */

static held_doc *doc_capsule_get(PyObject *cap, const char *what) {
    held_doc *h = (held_doc *)PyCapsule_GetPointer(cap, "teptris.document");
    if (h == NULL || h->doc == NULL) {
        PyErr_Format(PyExc_TypeError, "%s expects a loads_doc() document",
                     what);
        return NULL;
    }
    return h;
}

/* Attach the engine's concrete syntax tree before the first mutation.
 * The CST links every source statement to the DOM node it produced;
 * the engine builds it on demand from the document's source at the
 * first teptris_document_emit_preserving (the same build that
 * TEPTRIS_OPT_CST performs at parse time, without tripling the parse
 * cost of every loads_doc). A node detached by table_remove before
 * that build can no longer be linked to its statement, so the first
 * mutator call runs the build up front (one throwaway emit on an
 * unmutated document), and the document then behaves exactly as if it
 * had been parsed with TEPTRIS_OPT_CST. */
static int doc_ensure_cst(held_doc *h, const char *what) {
    if (h->cst_ready) return 1;
    char *buf = NULL;
    size_t len = 0;
    teptris_status st = teptris_document_emit_preserving(h->doc, &buf, &len);
    free(buf);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else {
            PyErr_Format(PyExc_ValueError,
                         "%s: the document has no source to build the CST "
                         "from", what);
        }
        return 0;
    }
    h->cst_ready = 1;
    return 1;
}

static const char *span_kind_str(teptris_span_kind kind) {
    switch (kind) {
    case TEPTRIS_SPAN_KEYVALUE: return "keyvalue";
    case TEPTRIS_SPAN_TABLE: return "table";
    case TEPTRIS_SPAN_TABLE_ARRAY: return "table_array";
    case TEPTRIS_SPAN_COMMENT: return "comment";
    default: return "unknown";
    }
}

/* sourcemap(doc) -> [(kind, start, end, line, column, key | None,
 *                     key_start, key_end, value_start, value_end), ...]
 * one tuple per statement, in source order. */
static PyObject *ext_doc_sourcemap(PyObject *self, PyObject *cap) {
    (void)self;
    held_doc *h = doc_capsule_get(cap, "sourcemap()");
    if (h == NULL) return NULL;
    teptris_sourcemap *m = teptris_document_sourcemap(h->doc);
    if (m == NULL) {
        PyErr_SetString(PyExc_ValueError,
                        "sourcemap(): the document has no source");
        return NULL;
    }
    size_t n = teptris_sourcemap_count(m);
    PyObject *out = PyList_New((Py_ssize_t)n);
    if (out == NULL) {
        teptris_sourcemap_free(m);
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        teptris_span_entry e;
        if (teptris_sourcemap_get(m, i, &e) != TEPTRIS_OK) {
            Py_DECREF(out);
            teptris_sourcemap_free(m);
            PyErr_SetString(PyExc_RuntimeError,
                            "sourcemap(): entry read failed");
            return NULL;
        }
        PyObject *key;
        if (e.key != NULL) {
            key = PyUnicode_DecodeUTF8(e.key, (Py_ssize_t)e.key_len,
                                       "replace");
            if (key == NULL) {
                Py_DECREF(out);
                teptris_sourcemap_free(m);
                return NULL;
            }
        } else {
            key = Py_None;
            Py_INCREF(key);
        }
        PyObject *row = Py_BuildValue(
            "(snnnnNnnnn)", span_kind_str(e.kind),
            (Py_ssize_t)e.start_offset, (Py_ssize_t)e.end_offset,
            (Py_ssize_t)e.line, (Py_ssize_t)e.column, key,
            (Py_ssize_t)e.key_start, (Py_ssize_t)e.key_end,
            (Py_ssize_t)e.value_start, (Py_ssize_t)e.value_end);
        if (row == NULL) {
            Py_DECREF(out);
            teptris_sourcemap_free(m);
            return NULL;
        }
        PyList_SET_ITEM(out, (Py_ssize_t)i, row);
    }
    teptris_sourcemap_free(m);
    return out;
}

/* span(doc, path) -> (start, end) | None: the source span of the
 * statement that directly defines the node the engine's path lookup
 * resolves (teptris#259 lookup + teptris_document_node_span): a
 * key/value statement's value bytes, or a [table] / [[array-of-tables]]
 * header's bytes. Array-indexed paths resolve too (items.0.sku). None
 * when the path does not resolve or the node has no statement of its
 * own (the root, implicit or dotted tables, array elements); ValueError
 * on a malformed path. */
static PyObject *ext_doc_span(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj;
    if (!PyArg_ParseTuple(args, "OO:span", &cap, &pathobj)) return NULL;
    held_doc *h = doc_capsule_get(cap, "span()");
    if (h == NULL) return NULL;
    Py_ssize_t plen = 0;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n = NULL;
    teptris_status st =
        teptris_document_lookup(h->doc, path, (size_t)plen, &n);
    if (st == TEPTRIS_ERR_STATE) Py_RETURN_NONE;
    if (st == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
    if (st != TEPTRIS_OK) {
        PyErr_Format(PyExc_ValueError, "span: malformed path: %R", pathobj);
        return NULL;
    }
    size_t start = 0, end = 0;
    st = teptris_document_node_span(h->doc, n, &start, &end);
    if (st == TEPTRIS_ERR_STATE) Py_RETURN_NONE;
    if (st == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
    if (st != TEPTRIS_OK) {
        PyErr_SetString(PyExc_ValueError, "span: node span failed");
        return NULL;
    }
    /* the engine built the CST on demand for the span */
    h->cst_ready = 1;
    return Py_BuildValue("(nn)", (Py_ssize_t)start, (Py_ssize_t)end);
}

/* get(doc, path) -> object: the value at the TOML path, materialized
 * exactly like loads() (dict/list/scalars/datetimes) through the
 * engine's path lookup (teptris_document_lookup, teptris#259). None
 * when the path does not resolve; ValueError on a malformed path. */
static PyObject *ext_doc_get(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj;
    if (!PyArg_ParseTuple(args, "OO:get", &cap, &pathobj)) return NULL;
    held_doc *h = doc_capsule_get(cap, "get()");
    if (h == NULL) return NULL;
    Py_ssize_t plen = 0;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n = NULL;
    teptris_status st =
        teptris_document_lookup(h->doc, path, (size_t)plen, &n);
    if (st == TEPTRIS_ERR_STATE) Py_RETURN_NONE;
    if (st == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
    if (st != TEPTRIS_OK) {
        PyErr_Format(PyExc_ValueError, "get: malformed path: %R", pathobj);
        return NULL;
    }
    return obj_from_node(n);
}

/* diagnostics(data: bytes, strict: int = 0) -> [(status, line, column,
 * message, (start, end)), ...] - every error the recovery pass
 * confirms, in source order ([] = valid document). strict=1 runs the
 * pass with TEPTRIS_OPT_STRICT_TOML_1_0 (the TOML 1.0 grammar). */
static PyObject *ext_diagnostics(PyObject *self, PyObject *args) {
    (void)self;
    const char *data;
    Py_ssize_t len;
    int strict = 0;
    if (!PyArg_ParseTuple(args, "y#|i:diagnostics", &data, &len, &strict))
        return NULL;
    teptris_options opts = {0};
    if (strict) opts.flags = TEPTRIS_OPT_STRICT_TOML_1_0;
    teptris_diagnostics *d = NULL;
    teptris_status pst = teptris_parse_diagnostics(
        data, (size_t)len, strict ? &opts : NULL, &d);
    if (d == NULL) {
        if (pst == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
        PyErr_SetString(PyExc_RuntimeError, "diagnostics(): parse failed");
        return NULL;
    }
    size_t n = teptris_diagnostics_count(d);
    PyObject *out = PyList_New((Py_ssize_t)n);
    if (out == NULL) {
        teptris_diagnostics_free(d);
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        const teptris_error *e = teptris_diagnostics_at(d, i);
        if (e == NULL) {
            Py_DECREF(out);
            teptris_diagnostics_free(d);
            PyErr_SetString(PyExc_RuntimeError,
                            "diagnostics(): entry read failed");
            return NULL;
        }
        PyObject *msg = PyUnicode_DecodeUTF8(
            e->message, (Py_ssize_t)strlen(e->message), "replace");
        if (msg == NULL) {
            Py_DECREF(out);
            teptris_diagnostics_free(d);
            return NULL;
        }
        PyObject *row = Py_BuildValue(
            "(innN(nn))", (int)e->status, (Py_ssize_t)e->line,
            (Py_ssize_t)e->column, msg, (Py_ssize_t)e->start_offset,
            (Py_ssize_t)e->end_offset);
        if (row == NULL) {
            Py_DECREF(out);
            teptris_diagnostics_free(d);
            return NULL;
        }
        PyList_SET_ITEM(out, (Py_ssize_t)i, row);
    }
    teptris_diagnostics_free(d);
    return out;
}

/* Resolve a TOML path for a CST mutator through the engine's path
 * lookup (teptris_document_lookup, teptris#259): returns the addressed
 * node or NULL with ValueError/MemoryError set. Malformed
 * (TEPTRIS_ERR_ARG) and unresolvable (TEPTRIS_ERR_STATE) paths both
 * raise ValueError (the pre-0.3.42 path-walk error contract). */
static const teptris_node *doc_lookup_mutation(held_doc *h,
                                               const char *what,
                                               const char *path,
                                               Py_ssize_t plen) {
    const teptris_node *n = NULL;
    teptris_status st =
        teptris_document_lookup(h->doc, path, (size_t)plen, &n);
    if (st == TEPTRIS_OK) return n;
    if (st == TEPTRIS_ERR_ALLOC) {
        PyErr_NoMemory();
    } else if (st == TEPTRIS_ERR_ARG) {
        PyErr_Format(PyExc_ValueError, "%s: malformed path", what);
    } else {
        PyErr_Format(PyExc_ValueError, "%s: the path does not resolve",
                     what);
    }
    return NULL;
}

/* set_value(doc, path, text): replace the value at the path. The text
 * is TOML value text, validated by the engine - a rejected text leaves
 * the document unchanged. */
static PyObject *ext_doc_set_value(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj, *textobj;
    if (!PyArg_ParseTuple(args, "OOO:set_value", &cap, &pathobj, &textobj))
        return NULL;
    held_doc *h = doc_capsule_get(cap, "set_value()");
    if (h == NULL) return NULL;
    Py_ssize_t tlen = 0;
    const char *text = PyUnicode_AsUTF8AndSize(textobj, &tlen);
    if (text == NULL) return NULL;
    Py_ssize_t plen = 0;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "set_value()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "set_value()")) return NULL;
    teptris_status st = teptris_node_set_value(h->doc, n, text,
                                               (size_t)tlen);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "set_value: the target must be a value (a scalar, "
                            "inline table or array - not a section or the "
                            "root) and the text must be exactly one TOML "
                            "value");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* table_set(doc, path, key, text): set or insert key in the table the
 * path addresses (the empty path is the root table). */
static PyObject *ext_doc_table_set(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj, *keyobj, *textobj;
    if (!PyArg_ParseTuple(args, "OOOO:table_set", &cap, &pathobj, &keyobj,
                          &textobj))
        return NULL;
    held_doc *h = doc_capsule_get(cap, "table_set()");
    if (h == NULL) return NULL;
    Py_ssize_t klen = 0, tlen = 0, plen = 0;
    const char *key = PyUnicode_AsUTF8AndSize(keyobj, &klen);
    if (key == NULL) return NULL;
    const char *text = PyUnicode_AsUTF8AndSize(textobj, &tlen);
    if (text == NULL) return NULL;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "table_set()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "table_set()")) return NULL;
    teptris_status st = teptris_node_table_set_value(
        h->doc, n, key, (size_t)klen, text, (size_t)tlen);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "table_set: the target must be a table and the "
                            "text must be exactly one TOML value");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* table_remove(doc, path, key): remove key from the table the path
 * addresses (the empty path is the root table). */
static PyObject *ext_doc_table_remove(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj, *keyobj;
    if (!PyArg_ParseTuple(args, "OOO:table_remove", &cap, &pathobj, &keyobj))
        return NULL;
    held_doc *h = doc_capsule_get(cap, "table_remove()");
    if (h == NULL) return NULL;
    Py_ssize_t klen = 0, plen = 0;
    const char *key = PyUnicode_AsUTF8AndSize(keyobj, &klen);
    if (key == NULL) return NULL;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "table_remove()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "table_remove()")) return NULL;
    teptris_status st = teptris_node_table_remove(h->doc, n, key,
                                                  (size_t)klen);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else if (st == TEPTRIS_ERR_STATE) {
            PyErr_SetString(PyExc_ValueError, "table_remove: no such key");
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "table_remove: the target must be a table and "
                            "the key must not be a section");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* array_append(doc, path, text): append one element to the array value
 * the path addresses. */
static PyObject *ext_doc_array_append(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj, *textobj;
    if (!PyArg_ParseTuple(args, "OOO:array_append", &cap, &pathobj, &textobj))
        return NULL;
    held_doc *h = doc_capsule_get(cap, "array_append()");
    if (h == NULL) return NULL;
    Py_ssize_t tlen = 0, plen = 0;
    const char *text = PyUnicode_AsUTF8AndSize(textobj, &tlen);
    if (text == NULL) return NULL;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "array_append()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "array_append()")) return NULL;
    teptris_status st = teptris_node_array_append(h->doc, n, text,
                                                  (size_t)tlen);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "array_append: the target must be an array value "
                            "(not an array of tables) and the text must be "
                            "exactly one TOML value");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* rename_key(doc, path, key, new_key): rename key in the table the path
 * addresses, keeping its value and the line's other bytes (CST,
 * teptris#260). key/new_key are decoded key names (not TOML
 * spellings). */
static PyObject *ext_doc_rename_key(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj, *keyobj, *newobj;
    if (!PyArg_ParseTuple(args, "OOOO:rename_key", &cap, &pathobj, &keyobj,
                          &newobj))
        return NULL;
    held_doc *h = doc_capsule_get(cap, "rename_key()");
    if (h == NULL) return NULL;
    Py_ssize_t klen = 0, nlen = 0, plen = 0;
    const char *key = PyUnicode_AsUTF8AndSize(keyobj, &klen);
    if (key == NULL) return NULL;
    const char *new_key = PyUnicode_AsUTF8AndSize(newobj, &nlen);
    if (new_key == NULL) return NULL;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "rename_key()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "rename_key()")) return NULL;
    teptris_status st = teptris_node_table_rename_key(
        h->doc, n, key, (size_t)klen, new_key, (size_t)nlen);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else if (st == TEPTRIS_ERR_STATE) {
            PyErr_SetString(PyExc_ValueError,
                            "rename_key: no such key in the table");
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "rename_key: the target must be a table; key "
                            "must not be a section and new_key must be a "
                            "non-empty, valid UTF-8 key name that does not "
                            "collide");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* remove_table(doc, path): remove the section table ([t]) or
 * array-of-tables element ([[t]]) the path addresses, with its whole
 * subtree (CST, teptris#260). */
static PyObject *ext_doc_remove_table(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *cap, *pathobj;
    if (!PyArg_ParseTuple(args, "OO:remove_table", &cap, &pathobj)) return NULL;
    held_doc *h = doc_capsule_get(cap, "remove_table()");
    if (h == NULL) return NULL;
    Py_ssize_t plen = 0;
    const char *path = PyUnicode_AsUTF8AndSize(pathobj, &plen);
    if (path == NULL) return NULL;
    const teptris_node *n =
        doc_lookup_mutation(h, "remove_table()", path, plen);
    if (n == NULL) return NULL;
    if (!doc_ensure_cst(h, "remove_table()")) return NULL;
    teptris_status st = teptris_document_table_remove(h->doc, n);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) {
            PyErr_NoMemory();
        } else if (st == TEPTRIS_ERR_STATE) {
            PyErr_SetString(PyExc_ValueError,
                            "remove_table: the table is not in the document");
        } else {
            PyErr_SetString(PyExc_ValueError,
                            "remove_table: the target must be an explicit "
                            "[section] table or [[array-of-tables]] (not the "
                            "root, an inline or implicit table)");
        }
        return NULL;
    }
    Py_RETURN_NONE;
}

/* emit_preserving(doc) -> str: the original bytes with every untouched
 * statement written back verbatim and only the mutations spliced. */
static PyObject *ext_doc_emit_preserving(PyObject *self, PyObject *cap) {
    (void)self;
    held_doc *h = doc_capsule_get(cap, "emit_preserving()");
    if (h == NULL) return NULL;
    char *buf = NULL;
    size_t len = 0;
    teptris_status st = teptris_document_emit_preserving(h->doc, &buf, &len);
    if (st != TEPTRIS_OK) {
        if (st == TEPTRIS_ERR_ALLOC) return PyErr_NoMemory();
        PyErr_SetString(PyExc_ValueError,
                        "emit_preserving: the document has no source or an "
                        "inserted key has no anchor to emit at");
        return NULL;
    }
    PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)len, "strict");
    free(buf);
    return out;
}

static PyObject *ext_schema_compile(PyObject *self, PyObject *args);
static PyObject *ext_schema_validate(PyObject *self, PyObject *args);

static PyMethodDef methods[] = {
    {"loads", ext_load, METH_VARARGS, "Parse TOML into Python objects."},
    {"loads_mode", ext_loads_mode, METH_VARARGS,
     "loads_mode(data, strict): parse TOML; strict=1 rejects the "
     "TOML 1.1-legalized constructs (the strict TOML 1.0 grammar)."},
    {"loads_batch", ext_loads_batch, METH_O,
     "Parse a list of TOML documents in one C call."},
    {"loads_lazy", ext_lazy_load, METH_VARARGS,
     "Parse TOML into a LazyNode; host objects materialize on access."},
    {"loads_doc", ext_loads_doc, METH_VARARGS,
     "loads_doc(bytes) -> doc: parse into a retained engine document "
     "(no Python objects); pair with dumps_doc."},
    {"dumps_doc", ext_dumps_doc, METH_O,
     "dumps_doc(doc) -> str: emit a loads_doc() document at C speed."},
    {"dumps", (PyCFunction)(void (*)(void))ext_dumps,
     METH_FASTCALL | METH_KEYWORDS,
     "Serialize a dict tree to canonical TOML via the shared emitter."},
    {"dumps_json_natural", ext_dumps_json_natural, METH_VARARGS,
     "Serialize a dict tree to natural JSON (real numbers, booleans, "
     "RFC 3339 datetimes, non-finite floats as null)."},
    {"engine_version", ext_version, METH_NOARGS,
     "Return the libteptris engine version string."},
    {"edit", ext_edit, METH_VARARGS,
     "edit(source, key_path, replacement) -> str: rewrite exactly the "
     "value bytes of one key = value line; every other byte survives. "
     "ValueError on an absent key or a malformed span/replacement."},
    {"sourcemap", ext_doc_sourcemap, METH_O,
     "sourcemap(doc) -> [(kind, start, end, line, column, key, "
     "key_start, key_end, value_start, value_end), ...]: every statement "
     "span of the document's source, in source order (teptris#250)."},
    {"span", ext_doc_span, METH_VARARGS,
     "span(doc, path) -> (start, end) | None: the source span of the "
     "statement that directly defines the node the path resolves to "
     "(a key/value's value bytes or a [t]/[[t]] header); None when it "
     "does not resolve or has no statement of its own."},
    {"get", ext_doc_get, METH_VARARGS,
     "get(doc, path) -> object | None: the value at a TOML path, "
     "materialized exactly like loads(); None when the path does not "
     "resolve; ValueError on a malformed path."},
    {"diagnostics", ext_diagnostics, METH_VARARGS,
     "diagnostics(data: bytes, strict: int = 0) -> [(status, line, "
     "column, message, (start, end)), ...]: every error the recovery "
     "pass confirms, in source order ([] = valid) (teptris#249). "
     "strict=1 uses the strict TOML 1.0 grammar."},
    {"set_value", ext_doc_set_value, METH_VARARGS,
     "set_value(doc, path, text): replace the value at the TOML path "
     "(CST, teptris#252). ValueError on a rejected text or target."},
    {"table_set", ext_doc_table_set, METH_VARARGS,
     "table_set(doc, path, key, text): set or insert key in the table "
     "the path addresses (CST, teptris#252)."},
    {"table_remove", ext_doc_table_remove, METH_VARARGS,
     "table_remove(doc, path, key): remove key from the table the path "
     "addresses (CST, teptris#252)."},
    {"array_append", ext_doc_array_append, METH_VARARGS,
     "array_append(doc, path, text): append one element to the array "
     "value the path addresses (CST, teptris#252)."},
    {"rename_key", ext_doc_rename_key, METH_VARARGS,
     "rename_key(doc, path, key, new_key): rename key in the table the "
     "path addresses, format-preserving (CST, teptris#260)."},
    {"remove_table", ext_doc_remove_table, METH_VARARGS,
     "remove_table(doc, path): remove the section table ([t]) or "
     "array-of-tables element ([[t]]) at the path with its subtree "
     "(CST, teptris#260)."},
    {"emit_preserving", ext_doc_emit_preserving, METH_O,
     "emit_preserving(doc) -> str: the original bytes with every "
     "untouched statement kept and only the mutations spliced (CST, "
     "teptris#252)."},
    {"compile_schema", ext_schema_compile, METH_VARARGS,
     "compile_schema(json) -> Schema capsule: compile the JSON Schema "
     "2020-12 practical subset (compile once, validate many). "
     "ValueError with the engine diag on unsupported constructs."},
    {"schema_validate", ext_schema_validate, METH_VARARGS,
     "schema_validate(sch, toml) -> str: the engine's JSON array of "
     "{path, schemaPath, message} objects ([] = valid). "
     "DecodeError when the document does not parse."},
    {"plan_build", ext_plan_build, METH_VARARGS,
     "Compile a Descriptor plan (rows, first_row)."},
    {"plan_emit", ext_plan_emit, METH_VARARGS,
     "Materialize one TOML document against a plan."},
    {NULL, NULL, 0, NULL}
};

static struct PyModuleDef mod = {PyModuleDef_HEAD_INIT, "teptris._native",
    "Native teptris binding (no fallback).", -1, methods};

PyMODINIT_FUNC PyInit__native(void) {
    PyObject *m = PyModule_Create(&mod);
    if (!m) return NULL;
    PyObject *dtmod = PyImport_ImportModule("datetime");
    if (dtmod == NULL) { Py_DECREF(m); return NULL; }
    tep_dt_datetime = PyObject_GetAttrString(dtmod, "datetime");
    tep_dt_date = PyObject_GetAttrString(dtmod, "date");
    tep_dt_time = PyObject_GetAttrString(dtmod, "time");
    tep_dt_timedelta = PyObject_GetAttrString(dtmod, "timedelta");
    tep_dt_timezone = PyObject_GetAttrString(dtmod, "timezone");
    Py_DECREF(dtmod);
    if (!tep_dt_datetime || !tep_dt_date || !tep_dt_time ||
        !tep_dt_timedelta || !tep_dt_timezone) {
        Py_DECREF(m);
        return NULL;
    }
    PyDateTime_IMPORT;
    if (PyDateTimeAPI == NULL) { Py_DECREF(m); return NULL; }
    tep_tz_cache = PyDict_New();
    if (tep_tz_cache == NULL) { Py_DECREF(m); return NULL; }
    tep_tz_lock = PyThread_allocate_lock();
    if (tep_tz_lock == NULL) { Py_DECREF(m); return NULL; }
    TomlDecodeError = PyErr_NewException("teptris._native.DecodeError", NULL, NULL);
    Py_INCREF(TomlDecodeError);
    PyModule_AddObject(m, "DecodeError", TomlDecodeError);
    LazyNodeType = (PyTypeObject *)PyType_FromSpec(&LazyNode_spec);
    LazyOwnerType = (PyTypeObject *)PyType_FromSpec(&LazyOwner_spec);
    if (LazyNodeType == NULL || LazyOwnerType == NULL) {
        Py_DECREF(m);
        return NULL;
    }
    Py_INCREF(LazyNodeType);
    Py_INCREF(LazyOwnerType);
    PyModule_AddObject(m, "LazyNode", (PyObject *)LazyNodeType);
    PyModule_AddObject(m, "LazyOwner", (PyObject *)LazyOwnerType);
    return m;
}
/* ---- schema validation (engine 0.3.20) ---------------------------
 * compile_schema(json) -> Schema capsule; schema_validate(sch, toml)
 * -> the engine's JSON array string ("[]" = valid). Compile failures
 * raise ValueError carrying the engine's diag JSON (unsupported
 * constructs are named, never silently ignored); documents that do
 * not parse raise DecodeError. */

static void schema_capsule_destructor(PyObject *cap)
{
    teptris_schema *sch = (teptris_schema *)PyCapsule_GetPointer(
        cap, "teptris.schema");
    if (sch) {
        teptris_schema_free(sch);
    }
}

static PyObject *ext_schema_compile(PyObject *self, PyObject *args)
{
    const char *json;
    Py_ssize_t len;
    if (!PyArg_ParseTuple(args, "s#", &json, &len)) {
        return NULL;
    }
    teptris_schema *sch = NULL;
    char *diag = NULL;
    size_t diag_len = 0;
    teptris_status st =
        teptris_schema_compile(json, (size_t)len, &sch, &diag, &diag_len);
    if (st != TEPTRIS_OK || sch == NULL) {
        PyObject *msg = PyUnicode_FromStringAndSize(
            diag != NULL ? diag : "invalid schema",
            diag != NULL ? (Py_ssize_t)diag_len : -1);
        teptris_diag_free(diag);
        if (sch != NULL) teptris_schema_free(sch);
        if (msg == NULL) {
            PyErr_SetString(PyExc_ValueError, "schema rejected");
        }
        else {
            PyObject *fmt = PyUnicode_FromString("schema rejected: %s");
            PyObject *ex = fmt ? PyObject_CallFunction(
                PyExc_ValueError, "S", msg) : NULL;
            Py_XDECREF(fmt);
            Py_DECREF(msg);
            if (ex == NULL) return NULL;
            PyErr_SetObject(PyExc_ValueError, ex);
            Py_DECREF(ex);
        }
        return NULL;
    }
    PyObject *cap = PyCapsule_New(sch, "teptris.schema",
                                  schema_capsule_destructor);
    if (cap == NULL) {
        teptris_schema_free(sch);
        return NULL;
    }
    return cap;
}

static PyObject *ext_schema_validate(PyObject *self, PyObject *args)
{
    PyObject *cap;
    const char *toml;
    Py_ssize_t len;
    if (!PyArg_ParseTuple(args, "Os#", &cap, &toml, &len)) {
        return NULL;
    }
    teptris_schema *sch = (teptris_schema *)PyCapsule_GetPointer(
        cap, "teptris.schema");
    if (sch == NULL) {
        return NULL;
    }
    char *buf = NULL;
    size_t out_len = 0;
    teptris_status st = teptris_schema_validate(sch, toml, (size_t)len,
                                                &buf, &out_len);
    if (st == TEPTRIS_ERR_SYNTAX || st == TEPTRIS_ERR_SEMANTIC ||
        st == TEPTRIS_ERR_ENCODING || st == TEPTRIS_ERR_DEPTH) {
        PyErr_SetString(TomlDecodeError,
                        teptris_status_string(st));
        return NULL;
    }
    if (st != TEPTRIS_OK) {
        PyErr_Format(PyExc_RuntimeError, "validation failed (status %d)",
                     (int)st);
        return NULL;
    }
    PyObject *out = PyUnicode_DecodeUTF8(buf, (Py_ssize_t)out_len,
                                         "strict");
    free(buf);
    return out;
}
