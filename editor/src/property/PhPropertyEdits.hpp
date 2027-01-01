#pragma once

#include <reflection/PhVariant.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QString>
#include <optional>
#include <string>
#include <vector>

class PhContainerInfo;
class PhObject;
class PhPropertyInfo;
class PhTypeInfo;

// How the panel addresses one row of a container property, and the edits that
// change one.
//
// Separate from PhPropertyModel because this half needs no Qt model, no runtime
// and no scene -- only an object and its reflection -- which is what makes it
// the half that can be tested. Every list and dictionary bug so far has been
// here: a list numbers its rows and a map names them, and code that assumes the
// first is silently wrong on the second (a map's container has no pushBack, and
// calling one is not an error, it simply does nothing).

// The keys of an associative container, in the order its rows are drawn. Empty
// for a list, whose rows are addressed by position.
std::vector<PhVariant> phContainerKeys(PhContainerInfo *container, void *ptr);

// The element at a row, whichever way its container addresses rows.
PhVariant phContainerElementAt(PhContainerInfo *container, void *ptr,
                               size_t row, const std::vector<PhVariant> &keys);

// Write one row. False when there is no such row.
bool phSetContainerElementAt(PhContainerInfo *container, void *ptr, int row,
                             const PhVariant &value);

// A key no entry is under yet. Adding to a map has to invent one: there is no
// position to append to.
PhVariant phFreshMapKey(PhContainerInfo *container, void *ptr);

// A writable container property, resolved to the live element store. Null when
// the property is not one, is read-only, or holds a set (which has no rows to
// address). Any reflected instance: a settings section is not a PhObject.
PhContainerInfo *
phResolveListProperty(void *object, PhTypeInfo *type,
                      const std::string &propertyName, PhVariant &current,
                      void *&ptr, const PhPropertyInfo **property = nullptr);
PhContainerInfo *phResolveListProperty(PhObject *object,
                                       const std::string &propertyName,
                                       PhVariant &current, void *&ptr);

// The C++ type of one row's value: the element of a list, the mapped value of
// a map (whose container keeps it apart from the key, not as its element).
const std::type_info *phContainerRowTypeId(PhContainerInfo *container);

// Which row editor an element gets, from its C++ type or -- for a type-erased
// container, which is what a script's list is -- from the name the member
// carries beside it.
QString phScalarElementKind(const std::type_info *elementType);
QString phElementKindByName(std::string_view typeName);
// The editor one row of a container gets: "ref", a scalar's, "record" for an
// object whose properties are rows of their own (PhMeta::Widget "records"), or
// empty for a row nothing can edit.
QString phElementKind(const PhPropertyInfo *property, PhContainerInfo *ci);

// What a newly added row starts as.
PhVariant phDefaultElementVariant(const QString &kind,
                                  const std::type_info *elementType);

// Whether a property names a scene's object by id -- a graph node's target
// (PhMeta::Ref), a script's reference -- rather than holding a resource.
bool phIsObjectRef(const PhPropertyInfo *property);
// The same for a container property's elements.
bool phIsObjectRefElement(const PhPropertyInfo *property);

// One row edit, as the container's new value -- what a settings section
// stores directly, and what the PhObject edits below commit. nullopt when the
// row cannot take it. A row added has `row` in it, or what a new one starts as
// when that is nothing.
std::optional<PhVariant> phListResized(void *object, PhTypeInfo *type,
                                       const std::string &propertyName,
                                       bool append, int eraseIndex,
                                       const PhVariant &row = {});
// What QML gives for a row to add: a text chosen for it, or nothing.
PhVariant phListRowFromQml(const QVariant &value);
// One row put where another is, those between moving up to fill its place. A
// map has no order to change.
std::optional<PhVariant> phListMoved(void *object, PhTypeInfo *type,
                                     const std::string &propertyName, int from,
                                     int to);
std::optional<PhVariant> phListElementSet(void *object, PhTypeInfo *type,
                                          const std::string &propertyName,
                                          int index, const PhVariant &value);
std::optional<PhVariant> phListKeyRenamed(void *object, PhTypeInfo *type,
                                          const std::string &propertyName,
                                          int index, const std::string &key);

// A container's new value as the edit a runtime applies to `object`.
std::optional<PhScenePropertyEdit>
phAsPropertyEdit(PhObject *object, std::string propertyName,
                 std::optional<PhVariant> value);

// Add a row, or erase one, and commit the whole container.
std::optional<PhScenePropertyEdit>
phMakeListResizeEdit(PhObject *object, std::string propertyName, bool append,
                     int eraseIndex, const PhVariant &row = {});

std::optional<PhScenePropertyEdit> phMakeListMoveEdit(PhObject *object,
                                                      std::string propertyName,
                                                      int from, int to);

// Point one row of an object-reference container at an id.
std::optional<PhScenePropertyEdit>
phMakeListStringElementEdit(PhObject *object, std::string propertyName,
                            int index, const std::string &id);

// Rename one entry of a map, keeping its value. Erase-and-reinsert, because a
// key is the address rather than a field: there is nothing to write over.
// Refuses an empty name and one already taken, either of which would lose an
// entry.
std::optional<PhScenePropertyEdit> phMakeMapKeyEdit(PhObject *object,
                                                    std::string propertyName,
                                                    int index,
                                                    const std::string &key);
