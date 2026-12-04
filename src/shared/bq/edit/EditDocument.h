#pragma once
// Editing core for the Stage 7 Editor (docs/TOOLS_EDITOR.md): a document holds one state value
// and an undo history of whole-state snapshots. Every edit goes through `edit()`, which records
// the state before the change. Snapshots keep undo exact for any operation; the states are small
// (a stamp body is 4 bytes a voxel) and the history is capped.
#include "bq/core/Types.h"

#include <string>
#include <utility>
#include <vector>

namespace bq::edit
{

template <class T>
class EditDocument
{
public:
    explicit EditDocument(size_t historyLimit = 128) : m_limit(historyLimit) {}

    const T& state() const { return m_state; }

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    const std::string& undoLabel() const { return m_undo.empty() ? empty() : m_undo.back().label; }
    const std::string& redoLabel() const { return m_redo.empty() ? empty() : m_redo.back().label; }
    size_t undoCount() const { return m_undo.size(); }

    bool undo() { return step(m_undo, m_redo); }
    bool redo() { return step(m_redo, m_undo); }

    // Ends a run of merged edits (call when a drag ends).
    void breakMerge() { m_mergeOpen = false; }

    // Unsaved changes since open / new / markSaved.
    bool dirty() const { return m_revision != m_savedRevision; }
    void markSaved() { m_savedRevision = m_revision; }
    // Changes on every edit, undo and redo (views use it to notice changes).
    u64 revision() const { return m_revision; }

protected:
    // Records an undo point and returns the state to change. Edits with the same non-zero
    // `mergeKey` in a row (a gizmo drag) share one undo point.
    T& edit(std::string label, u64 mergeKey = 0)
    {
        const bool merge = mergeKey != 0 && m_mergeOpen && !m_undo.empty() && m_undo.back().merge == mergeKey;
        if (!merge)
        {
            m_undo.push_back({m_state, std::move(label), mergeKey, m_revision});
            if (m_undo.size() > m_limit) m_undo.erase(m_undo.begin());
        }
        m_redo.clear();
        m_mergeOpen = mergeKey != 0;
        m_revision = ++m_nextRevision;
        return m_state;
    }

    // New or opened document: no history, not dirty.
    void reset(T state)
    {
        m_state = std::move(state);
        m_undo.clear();
        m_redo.clear();
        m_mergeOpen = false;
        m_revision = m_savedRevision = ++m_nextRevision;
    }

    T& mutableState() { return m_state; }

private:
    struct Entry
    {
        T state;
        std::string label;
        u64 merge = 0;
        u64 revision = 0;
    };

    bool step(std::vector<Entry>& from, std::vector<Entry>& to)
    {
        if (from.empty()) return false;
        Entry e = std::move(from.back());
        from.pop_back();
        to.push_back({std::move(m_state), e.label, 0, m_revision});
        m_state = std::move(e.state);
        m_revision = e.revision;
        m_mergeOpen = false;
        return true;
    }
    static const std::string& empty()
    {
        static const std::string s;
        return s;
    }

    T m_state{};
    std::vector<Entry> m_undo, m_redo;
    size_t m_limit;
    bool m_mergeOpen = false;
    u64 m_revision = 0, m_savedRevision = 0, m_nextRevision = 0;
};

} // namespace bq::edit
