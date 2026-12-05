#include "WasmFiles.h"

#include <QHash>

#include <emscripten.h>

EM_JS_DEPS(editor_wasm_files, "$UTF8ToString,$stringToUTF8,$lengthBytesUTF8");

// State kept on the JavaScript side:
//   handles  file id -> FileSystemFileHandle
//   entries  files waiting to be copied into the app after open or read
//   text     a file name or an error message waiting to be copied
//   queue    the file work in progress; see state.serial
EM_JS(void, editor_files_init, (), {
    if (Module.editorFiles) return;
    const state = { handles: new Map(), nextId: 1, entries: [], text: "", queue: Promise.resolve() };
    state.message = (error) => String((error && error.message) || error);
    // Reading and writing take time, and the user can start the next file
    // command meanwhile. Each piece of work therefore waits for the one
    // before it, including that one's report to the app: opening a file that
    // is just being saved under that name then finds it already open, instead
    // of a second tab getting the same file.
    state.serial = (task) => {
        const run = state.queue.then(task);
        state.queue = run.catch(() => {});
        return run;
    };
    state.keep = (handle) => {
        const id = state.nextId++;
        state.handles.set(id, handle);
        return id;
    };
    // The id of the handle that stands for the same file, or 0.
    state.idOf = async (handle) => {
        for (const [id, known] of state.handles) {
            if (await known.isSameEntry(handle)) return id;
        }
        return 0;
    };
    // The browser writes to a temporary file that takes the real one's place
    // when it is closed. If writing fails, the temporary file is dropped at
    // once and the real file is as it was.
    state.write = async (handle, bytes) => {
        const writable = await handle.createWritable();
        try {
            await writable.write(bytes);
            await writable.close();
        } catch (error) {
            await writable.abort().catch(() => {});
            throw error;
        }
    };
    state.contentOf = async (file) => new Uint8Array(await file.arrayBuffer());
    Module.editorFiles = state;
});

EM_JS(void, editor_files_open, (int request), {
    const state = Module.editorFiles;
    const finish = (entries) => {
        state.entries = entries;
        _editor_files_opened(request, entries.length);
    };

    const unreadable = (name) => ({ id: 0, kind: 2, name, bytes: new Uint8Array(0) });

    if (window.showOpenFilePicker) {
        // A file that cannot be read is reported as such and the others still
        // open. A handle is only kept once its content has been read, so one
        // that failed is not taken for an open file later.
        const fromHandles = async (handles) => {
            const entries = [];
            for (const handle of handles) {
                try {
                    const knownId = await state.idOf(handle);
                    if (knownId) {
                        entries.push({ id: knownId, kind: 1, name: handle.name, bytes: new Uint8Array(0) });
                    } else {
                        const bytes = await state.contentOf(await handle.getFile());
                        entries.push({ id: state.keep(handle), kind: 0, name: handle.name, bytes });
                    }
                } catch (error) {
                    entries.push(unreadable(handle.name));
                }
            }
            return entries;
        };
        window.showOpenFilePicker({ multiple: true }).then(
            (handles) => state.serial(async () => finish(await fromHandles(handles))).catch(() => finish([])),
            () => finish([]));
        return;
    }

    // No file handles in this browser: an upload field gives the content only.
    const input = document.createElement("input");
    input.type = "file";
    input.multiple = true;
    input.addEventListener("cancel", () => finish([]));
    input.addEventListener("change", async () => {
        const entries = [];
        for (const file of input.files) {
            try {
                entries.push({ id: 0, kind: 0, name: file.name, bytes: await state.contentOf(file) });
            } catch (error) {
                entries.push(unreadable(file.name));
            }
        }
        finish(entries);
    });
    input.click();
});

EM_JS(void, editor_files_read, (int request, int id), {
    const state = Module.editorFiles;
    const read = async () => {
        const handle = state.handles.get(id);
        return { id, kind: 0, name: handle.name, bytes: await state.contentOf(await handle.getFile()) };
    };
    state.serial(() => read().then(
        (entry) => {
            state.entries = [entry];
            _editor_files_read_done(request, 1);
        },
        (error) => {
            state.text = state.message(error);
            _editor_files_read_done(request, 0);
        }));
});

// Fields: 0 file id, 1 kind (0 read, 1 already open, 2 could not be read),
// 2 content length, 3 name length in UTF-8 bytes.
EM_JS(int, editor_files_entry_number, (int index, int field), {
    const entry = Module.editorFiles.entries[index];
    return [entry.id, entry.kind, entry.bytes.length, lengthBytesUTF8(entry.name)][field];
});

EM_JS(void, editor_files_entry_copy, (int index, char *name, int nameSize, char *bytes), {
    const entry = Module.editorFiles.entries[index];
    stringToUTF8(entry.name, name, nameSize);
    HEAPU8.set(entry.bytes, bytes);
});

EM_JS(void, editor_files_entries_clear, (), {
    Module.editorFiles.entries = [];
});

EM_JS(int, editor_files_text_length, (), {
    return lengthBytesUTF8(Module.editorFiles.text);
});

EM_JS(void, editor_files_text_copy, (char *buffer, int size), {
    stringToUTF8(Module.editorFiles.text, buffer, size);
    Module.editorFiles.text = "";
});

// Results reported to editor_files_saved: 0 failed, 1 saved, 2 cancelled,
// 3 not saved because the chosen file is open in another document.
EM_JS(void, editor_files_save, (int request, int id, const char *data, int size), {
    const state = Module.editorFiles;
    const bytes = HEAPU8.slice(data, data + size);
    const save = async () => state.write(state.handles.get(id), bytes);
    state.serial(() => save().then(
        () => {
            state.text = "";
            _editor_files_saved(request, 1, id);
        },
        (error) => {
            state.text = state.message(error);
            _editor_files_saved(request, 0, 0);
        }));
});

// `ownId` is the file the document already has, or 0: choosing that one again
// is fine, choosing the file of another document is not.
EM_JS(void, editor_files_save_as, (int request, const char *suggestedName, const char *data, int size, int keep, int ownId), {
    const state = Module.editorFiles;
    const bytes = HEAPU8.slice(data, data + size);
    const name = UTF8ToString(suggestedName);

    if (!window.showSaveFilePicker) {
        // No file handles in this browser: hand the content over as a download.
        const url = URL.createObjectURL(new Blob([bytes]));
        const link = document.createElement("a");
        link.href = url;
        link.download = name;
        link.click();
        setTimeout(() => URL.revokeObjectURL(url), 60000);
        state.text = name;
        _editor_files_saved(request, 1, 0);
        return;
    }

    const failed = (error) => {
        // Closing the picker without choosing a file is not an error.
        const cancelled = Boolean(error) && error.name === "AbortError";
        state.text = cancelled ? "" : state.message(error);
        _editor_files_saved(request, cancelled ? 2 : 0, 0);
    };
    // The picker has to open at once, while the click or key press counts;
    // what follows takes its turn among the other file work.
    const write = async (handle) => {
        const knownId = await state.idOf(handle);
        if (knownId !== 0 && knownId !== ownId) {
            state.text = handle.name;
            _editor_files_saved(request, 3, knownId);
            return;
        }
        await state.write(handle, bytes);
        state.text = handle.name;
        _editor_files_saved(request, 1, keep ? (knownId || state.keep(handle)) : 0);
    };
    window.showSaveFilePicker({ suggestedName: name }).then((handle) => state.serial(() => write(handle).catch(failed)), failed);
});

EM_JS(void, editor_files_release, (int id), {
    Module.editorFiles.handles.delete(id);
});

EM_JS(void, editor_files_set_unsaved_warning, (int enabled), {
    window.onbeforeunload = enabled
        ? (event) => {
            event.preventDefault();
            event.returnValue = "";
            return "";
        }
        : null;
});

namespace {

using OpenCallback = std::function<void(const QList<wasm_files::OpenedFile> &)>;
using ReadCallback = std::function<void(const QByteArray &, const QString &)>;
using SaveCallback = std::function<void(const wasm_files::SaveResult &)>;

int g_nextRequest = 1;
QHash<int, OpenCallback> g_openCallbacks;
QHash<int, ReadCallback> g_readCallbacks;
QHash<int, SaveCallback> g_saveCallbacks;

// The file name or error message the JavaScript side has waiting.
QString takeText()
{
    QByteArray buffer(editor_files_text_length() + 1, '\0');
    editor_files_text_copy(buffer.data(), static_cast<int>(buffer.size()));
    return QString::fromUtf8(buffer.constData());
}

// The files the JavaScript side has waiting after an open or a read.
QList<wasm_files::OpenedFile> takeEntries(int count)
{
    QList<wasm_files::OpenedFile> files;
    for (int index = 0; index < count; ++index) {
        wasm_files::OpenedFile file;
        file.fileId = editor_files_entry_number(index, 0);
        const int kind = editor_files_entry_number(index, 1);
        file.alreadyOpen = kind == 1;
        file.unreadable = kind == 2;
        file.bytes.resize(editor_files_entry_number(index, 2));
        QByteArray name(editor_files_entry_number(index, 3) + 1, '\0');
        editor_files_entry_copy(index, name.data(), static_cast<int>(name.size()), file.bytes.data());
        file.name = QString::fromUtf8(name.constData());
        files.append(file);
    }
    editor_files_entries_clear();
    return files;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void editor_files_opened(int request, int count)
{
    const QList<wasm_files::OpenedFile> files = takeEntries(count);
    if (const OpenCallback callback = g_openCallbacks.take(request))
        callback(files);
}

EMSCRIPTEN_KEEPALIVE void editor_files_read_done(int request, int ok)
{
    const ReadCallback callback = g_readCallbacks.take(request);
    if (!ok) {
        const QString error = takeText();
        if (callback)
            callback(QByteArray(), error.isEmpty() ? QStringLiteral("The file could not be read.") : error);
        return;
    }
    const QList<wasm_files::OpenedFile> files = takeEntries(1);
    if (callback)
        callback(files.first().bytes, QString());
}

EMSCRIPTEN_KEEPALIVE void editor_files_saved(int request, int status, int fileId)
{
    wasm_files::SaveResult result;
    result.fileId = fileId;
    const QString text = takeText();
    if (status == 1) {
        result.status = wasm_files::SaveStatus::Saved;
        result.name = text;
    } else if (status == 2) {
        result.status = wasm_files::SaveStatus::Cancelled;
    } else if (status == 3) {
        result.status = wasm_files::SaveStatus::OpenElsewhere;
        result.name = text;
    } else {
        result.status = wasm_files::SaveStatus::Failed;
        result.error = text.isEmpty() ? QStringLiteral("The file could not be written.") : text;
    }
    if (const SaveCallback callback = g_saveCallbacks.take(request))
        callback(result);
}

} // extern "C"

namespace wasm_files {

void open(std::function<void(const QList<OpenedFile> &)> done)
{
    editor_files_init();
    const int request = g_nextRequest++;
    g_openCallbacks.insert(request, std::move(done));
    editor_files_open(request);
}

void read(int fileId, std::function<void(const QByteArray &, const QString &)> done)
{
    editor_files_init();
    const int request = g_nextRequest++;
    g_readCallbacks.insert(request, std::move(done));
    editor_files_read(request, fileId);
}

void save(int fileId, const QByteArray &bytes, std::function<void(const SaveResult &)> done)
{
    editor_files_init();
    const int request = g_nextRequest++;
    g_saveCallbacks.insert(request, std::move(done));
    editor_files_save(request, fileId, bytes.constData(), static_cast<int>(bytes.size()));
}

void saveAs(const QString &suggestedName, const QByteArray &bytes, bool keepFile, int ownFileId,
            std::function<void(const SaveResult &)> done)
{
    editor_files_init();
    const int request = g_nextRequest++;
    g_saveCallbacks.insert(request, std::move(done));
    editor_files_save_as(request, suggestedName.toUtf8().constData(), bytes.constData(),
                         static_cast<int>(bytes.size()), keepFile ? 1 : 0, ownFileId);
}

void release(int fileId)
{
    editor_files_init();
    editor_files_release(fileId);
}

void setUnsavedWarning(bool enabled)
{
    editor_files_set_unsaved_warning(enabled ? 1 : 0);
}

} // namespace wasm_files
