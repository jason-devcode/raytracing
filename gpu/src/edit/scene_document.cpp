#include "scene_document.h"

#include <algorithm>
#include <cstring>

std::vector<EntityId> SceneDocument::children(EntityId id) const {
    std::vector<EntityId> out;
    for (const auto& [k, e] : all)
        if (e.parent == id) out.push_back(k);
    return out;
}

bool SceneDocument::visible(EntityId id) const {
    for (const Entity* e = find(id); e; e = find(e->parent)) {
        if (!e->visible) return false;
        if (!e->parent) return true;
    }
    return false;
}

bool SceneDocument::world(EntityId id, Xform& out) const {
    const Entity* e = find(id);
    if (!e) return false;
    toMatrix(e->transform, out);
    for (e = find(e->parent); e; e = find(e->parent)) {
        Xform up;
        toMatrix(e->transform, up);
        multiply(up, out, out);
    }
    return true;
}

// ---------------------------------------------------------------- la historia

void SceneDocument::open(std::string label) {
    if (depth++ == 0) current = {std::move(label), {}, false};
}

void SceneDocument::close() {
    if (--depth > 0 || current.changes.empty()) return;
    past.push_back(std::move(current));
    current = {};
    if (past.size() > kHistory) past.erase(past.begin());
}

void SceneDocument::apply(const Change& c, bool forward) {
    ++version;
    if (c.object) {
        const bool hide = c.nowHidden == forward;
        const auto at = std::lower_bound(gone.begin(), gone.end(), c.object);
        const bool there = at != gone.end() && *at == c.object;
        if (hide && !there) gone.insert(at, c.object);
        else if (!hide && there) gone.erase(at);
        ++hiddenVersion;
        return;
    }
    const std::optional<Entity>& now = forward ? c.after : c.before;
    if (now) all[c.id] = *now;
    else all.erase(c.id);
}

void SceneDocument::commit(Change c, const std::string& label, bool merge) {
    apply(c, true);
    future.clear();
    if (depth > 0) {
        current.changes.push_back(std::move(c));
        return;
    }
    if (merge && !past.empty() && past.back().mergeable && past.back().label == label && past.back().changes.size() == 1 && past.back().changes[0].id == c.id) {
        past.back().changes[0].after = std::move(c.after);
        return;
    }
    Record r{label, {}, merge};
    r.changes.push_back(std::move(c));
    past.push_back(std::move(r));
    if (past.size() > kHistory) past.erase(past.begin());
}

bool SceneDocument::undo() {
    if (past.empty() || depth) return false;
    for (auto it = past.back().changes.rbegin(); it != past.back().changes.rend(); ++it) apply(*it, false);
    past.back().mergeable = false;
    future.push_back(std::move(past.back()));
    past.pop_back();
    return true;
}

bool SceneDocument::redo() {
    if (future.empty() || depth) return false;
    for (const Change& c : future.back().changes) apply(c, true);
    past.push_back(std::move(future.back()));
    future.pop_back();
    return true;
}

// ---------------------------------------------------------------- los cambios

EntityId SceneDocument::create(Entity e) {
    if (e.parent && !find(e.parent)) e.parent = 0;
    const EntityId id = next++;
    Change c;
    c.id = id;
    c.after = std::move(e);
    commit(std::move(c), "Crear");
    return id;
}

bool SceneDocument::remove(EntityId id) {
    if (!find(id)) return false;
    Step step(*this, "Borrar");
    for (EntityId k : children(id)) remove(k); // primero los hijos: al deshacer, vuelven después de su padre
    Change c;
    c.id = id;
    c.before = *find(id);
    commit(std::move(c), "Borrar");
    return true;
}

EntityId SceneDocument::duplicate(EntityId id) {
    const Entity* e = find(id);
    if (!e) return 0;
    Step step(*this, "Duplicar");
    const std::vector<EntityId> kids = children(id);
    const EntityId copy = create(*e);
    for (EntityId k : kids)
        if (const EntityId c = duplicate(k)) edit(c, "Duplicar", [&](Entity& x) { x.parent = copy; });
    return copy;
}

bool SceneDocument::edit(EntityId id, const std::string& label, const std::function<void(Entity&)>& change, bool merge) {
    const Entity* e = find(id);
    if (!e) return false;
    Change c;
    c.id = id;
    c.before = *e;
    c.after = *e;
    change(*c.after);
    // Un padre que no existe, o que cuelga de ella, dejaría la escena rota.
    for (EntityId up = c.after->parent; up;) {
        const Entity* p = up == id ? nullptr : find(up);
        if (!p) {
            c.after->parent = c.before->parent;
            break;
        }
        up = p->parent;
    }
    commit(std::move(c), label, merge);
    return true;
}

bool SceneDocument::reparent(EntityId id, EntityId parent) {
    if (!find(id) || (parent && !find(parent))) return false;
    for (EntityId up = parent; up; up = find(up)->parent)
        if (up == id) return false;
    Xform here, base, inverse, local;
    world(id, here);
    Transform t = find(id)->transform;
    if (parent) {
        if (!world(parent, base) || !invert(base, inverse)) return false;
        multiply(inverse, here, local);
    } else {
        std::memcpy(local, here, sizeof local);
    }
    fromMatrix(local, t); // (con padres estirados de forma desigual puede quedar algo distinto)
    return edit(id, "Cambiar de padre", [&](Entity& e) {
        e.parent = parent;
        e.transform = t;
    });
}

EntityId SceneDocument::adopt(ObjectId object, Entity replacement) {
    Step step(*this, "Hacer editable");
    hide(object);
    return create(std::move(replacement));
}

void SceneDocument::hide(ObjectId object) {
    if (!object || std::binary_search(gone.begin(), gone.end(), object)) return;
    Change c;
    c.object = object;
    c.nowHidden = true;
    commit(std::move(c), "Ocultar");
}

void SceneDocument::show(ObjectId object) {
    if (!std::binary_search(gone.begin(), gone.end(), object)) return;
    Change c;
    c.object = object;
    commit(std::move(c), "Mostrar");
}

void SceneDocument::clear() {
    all.clear();
    gone.clear();
    past.clear();
    future.clear();
    next = 1;
    environment = {};
    ++hiddenVersion;
    saved = ++version;
}

void SceneDocument::restore(EntityId id, Entity e) {
    all[id] = std::move(e);
    next = std::max(next, id + 1);
    ++version;
}

void SceneDocument::restoreHidden(std::vector<ObjectId> objects) {
    std::sort(objects.begin(), objects.end());
    objects.erase(std::unique(objects.begin(), objects.end()), objects.end());
    gone = std::move(objects);
    ++hiddenVersion;
    ++version;
}
