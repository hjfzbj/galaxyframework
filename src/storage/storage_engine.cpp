// storage/storage_engine.cpp
//
// Implementation of the structured storage engine (section 5.3).
#include "storage_engine.hpp"

#include <cstdint>
#include <optional>
#include <utility>

#include "db_io_thread.hpp"
#include "log/logger.hpp"
#include "sqlite_database.hpp"
#include "utils/platform/platform.hpp"

namespace galaxy::core::storage {

using galaxy::core::db::Database;
using galaxy::core::db::DbIoThread;
using galaxy::core::db::DbResult;
using galaxy::core::db::DbTaskType;
using galaxy::core::db::PostResult;
using galaxy::core::db::Statement;
using galaxy::core::platform::system_now_ms;

StorageEngine::StorageEngine(DbIoThread& db_io) : db_io_(db_io) {}

// ---------------------------------------------------------------------------
// writeStorageObject
// ---------------------------------------------------------------------------
bool StorageEngine::writeStorageObject(
    int caller_player_id,
    const std::string& collection,
    const std::string& key,
    const std::vector<uint8_t>& value,
    int permission, int64_t expected_version) {
    // Section 5.3: value max 1 MB.
    if (value.size() > kStorageMaxValueBytes) {
        LOG_WARN("storage") << "writeStorageObject rejected: value too large ("
                            << value.size() << " > " << kStorageMaxValueBytes
                            << ") collection=" << collection << " key=" << key;
        return false;
    }
    // Section 5.3: collection/key length caps (defensive bound against
    // oversized identifiers).
    if (collection.size() > kStorageMaxCollectionLen) {
        LOG_WARN("storage") << "writeStorageObject rejected: collection too long ("
                            << collection.size() << " > " << kStorageMaxCollectionLen
                            << ") key=" << key;
        return false;
    }
    if (key.size() > kStorageMaxKeyLen) {
        LOG_WARN("storage") << "writeStorageObject rejected: key too long ("
                            << key.size() << " > " << kStorageMaxKeyLen
                            << ") collection=" << collection;
        return false;
    }
    // Section 5.3: permission must be 0..3.
    if (permission < OwnerRead || permission > PublicWrite) {
        LOG_WARN("storage") << "writeStorageObject rejected: invalid permission="
                            << permission << " collection=" << collection
                            << " key=" << key;
        return false;
    }

    // Capture by value: if post_sync_write times out, the task may still
    // execute later on db_io. References to the caller's stack would dangle.
    bool result = false;
    bool ok = db_io_.post_sync_write<bool>(
        DbTaskType::ImmediateSave,
        [caller_player_id, collection, key, value, permission, expected_version](
            Database& db) -> bool {
            int64_t now = system_now_ms();

            if (expected_version >= 0) {
                // Optimistic concurrency: verify the current version matches.
                Statement sel = db.prepare(
                    "SELECT version FROM storage_objects"
                    " WHERE collection = ? AND owner_id = ? AND key = ?;");
                if (!sel.valid()) return false;
                sel.bind(1, collection);
                sel.bind(2, caller_player_id);
                sel.bind(3, key);
                if (sel.step() != DbResult::Ok) {
                    // Object does not exist: cannot match any expected version.
                    return false;
                }
                int64_t current_version = sel.column_int64(0);
                if (current_version != expected_version) {
                    // Version mismatch (error 5002, section 5.3).
                    return false;
                }
                // Version matches: update with version + 1.
                Statement upd = db.prepare(
                    "UPDATE storage_objects"
                    " SET value = ?, permission = ?, version = ?,"
                    " updated_at = ?"
                    " WHERE collection = ? AND owner_id = ? AND key = ?;");
                if (!upd.valid()) return false;
                const void* blob = value.empty() ? static_cast<const void*>("") : static_cast<const void*>(value.data());
                upd.bind(1, blob, static_cast<int>(value.size()));
                upd.bind(2, permission);
                upd.bind(3, current_version + 1);
                upd.bind(4, now);
                upd.bind(5, collection);
                upd.bind(6, caller_player_id);
                upd.bind(7, key);
                return (upd.step() == DbResult::Done);
            }

            // expected_version == -1: skip version check, upsert.
            // On conflict(collection, owner_id, key), update all fields and
            // increment version. New rows get version 0.
            Statement ups = db.prepare(
                "INSERT INTO storage_objects"
                " (collection, key, owner_id, value, permission,"
                "  version, created_at, updated_at)"
                " VALUES (?, ?, ?, ?, ?, ?, ?, ?)"
                " ON CONFLICT(collection, owner_id, key) DO UPDATE SET"
                "  value = excluded.value,"
                "  permission = excluded.permission,"
                "  version = storage_objects.version + 1,"
                "  updated_at = excluded.updated_at;");
            if (!ups.valid()) return false;
            const void* blob = value.empty() ? static_cast<const void*>("") : static_cast<const void*>(value.data());
            ups.bind(1, collection);
            ups.bind(2, key);
            ups.bind(3, caller_player_id);
            ups.bind(4, blob, static_cast<int>(value.size()));
            ups.bind(5, permission);
            ups.bind(6, 0);  // initial version for new rows
            ups.bind(7, now);
            ups.bind(8, now);
            return (ups.step() == DbResult::Done);
        },
        result);
    return ok && result;
}

// ---------------------------------------------------------------------------
// readStorageObject
// ---------------------------------------------------------------------------
bool StorageEngine::readStorageObject(
    int caller_player_id,
    const std::string& collection,
    int owner_id, const std::string& key,
    std::vector<uint8_t>& out_value) {
    // Use optional to distinguish "not found / denied" (nullopt) from
    // "found with empty value" (some(empty vector)).
    std::optional<std::vector<uint8_t>> result;
    bool ok = db_io_.post_read<std::optional<std::vector<uint8_t>>>(
        [caller_player_id, collection, owner_id, key](
            Database& db) -> std::optional<std::vector<uint8_t>> {
            Statement stmt = db.prepare(
                "SELECT value, permission FROM storage_objects"
                " WHERE collection = ? AND owner_id = ? AND key = ?;");
            if (!stmt.valid()) return std::nullopt;
            stmt.bind(1, collection);
            stmt.bind(2, owner_id);
            stmt.bind(3, key);
            if (stmt.step() != DbResult::Ok) {
                // Object not found.
                return std::nullopt;
            }
            int perm = stmt.column_int(1);
            // Permission check (section 5.3): PUBLIC_READ (2) or above, or
            // the caller is the owner.
            if (caller_player_id != owner_id && perm < PublicRead) {
                return std::nullopt;
            }
            return stmt.column_blob(0);
        },
        result);
    if (!ok || !result.has_value()) {
        return false;
    }
    out_value = std::move(result.value());
    return true;
}

// ---------------------------------------------------------------------------
// readStorageObjects
// ---------------------------------------------------------------------------
std::vector<StorageObject> StorageEngine::readStorageObjects(
    int caller_player_id,
    const std::string& collection,
    int owner_id,
    const std::vector<std::string>& keys) {
    std::vector<StorageObject> result;
    bool ok = db_io_.post_read<std::vector<StorageObject>>(
        [caller_player_id, collection, owner_id, keys](
            Database& db) -> std::vector<StorageObject> {
            std::vector<StorageObject> out;
            out.reserve(keys.size());
            // Prepare once, rebind per key (section 5.2: single failed
            // statement is logged and not retried; we skip missing keys).
            Statement stmt = db.prepare(
                "SELECT id, collection, key, owner_id, value, permission,"
                " version, created_at, updated_at"
                " FROM storage_objects"
                " WHERE collection = ? AND owner_id = ? AND key = ?;");
            if (!stmt.valid()) return out;
            for (const auto& k : keys) {
                stmt.reset_bindings();
                stmt.bind(1, collection);
                stmt.bind(2, owner_id);
                stmt.bind(3, k);
                if (stmt.step() != DbResult::Ok) {
                    continue;  // key not found, skip
                }
                int perm = stmt.column_int(5);
                if (caller_player_id != owner_id && perm < PublicRead) {
                    continue;  // permission denied, skip
                }
                StorageObject obj;
                obj.id = stmt.column_int64(0);
                obj.collection = stmt.column_text(1);
                obj.key = stmt.column_text(2);
                obj.ownerId = stmt.column_int(3);
                obj.value = stmt.column_blob(4);
                obj.permission = perm;
                obj.version = stmt.column_int64(6);
                obj.createdAt = stmt.column_int64(7);
                obj.updatedAt = stmt.column_int64(8);
                out.push_back(std::move(obj));
            }
            return out;
        },
        result);
    if (!ok) {
        return {};
    }
    return result;
}

// ---------------------------------------------------------------------------
// listStorageObjects
// ---------------------------------------------------------------------------
std::vector<StorageObject> StorageEngine::listStorageObjects(
    int caller_player_id,
    const std::string& collection,
    int owner_id, int limit, int64_t cursor) {
    // Section 5.3: limit forced cap at 100.
    int effective_limit = limit;
    if (effective_limit > kStorageListLimitCap) {
        LOG_WARN("storage") << "listStorageObjects limit truncated from "
                            << limit << " to " << kStorageListLimitCap
                            << " collection=" << collection
                            << " owner=" << owner_id;
        effective_limit = kStorageListLimitCap;
    }
    if (effective_limit <= 0) {
        return {};
    }
    // cursor=0 means first page; use INT64_MAX so id < ? matches all.
    int64_t effective_cursor = (cursor > 0) ? cursor : INT64_MAX;

    std::vector<StorageObject> result;
    bool ok = db_io_.post_read<std::vector<StorageObject>>(
        [caller_player_id, collection, owner_id, effective_limit, effective_cursor](
            Database& db) -> std::vector<StorageObject> {
            std::vector<StorageObject> out;
            // Permission filter (section 5.3): a non-owner caller can only
            // see objects with permission >= PublicRead. The owner sees all
            // their own objects regardless of permission.
            Statement stmt = db.prepare(
                "SELECT id, collection, key, owner_id, value, permission,"
                " version, created_at, updated_at"
                " FROM storage_objects"
                " WHERE collection = ? AND owner_id = ? AND id < ?"
                " AND (? = owner_id OR permission >= ?)"
                " ORDER BY id DESC"
                " LIMIT ?;");
            if (!stmt.valid()) return out;
            stmt.bind(1, collection);
            stmt.bind(2, owner_id);
            stmt.bind(3, effective_cursor);
            stmt.bind(4, caller_player_id);
            stmt.bind(5, static_cast<int>(PublicRead));
            stmt.bind(6, effective_limit);
            while (stmt.step() == DbResult::Ok) {
                StorageObject obj;
                obj.id = stmt.column_int64(0);
                obj.collection = stmt.column_text(1);
                obj.key = stmt.column_text(2);
                obj.ownerId = stmt.column_int(3);
                obj.value = stmt.column_blob(4);
                obj.permission = stmt.column_int(5);
                obj.version = stmt.column_int64(6);
                obj.createdAt = stmt.column_int64(7);
                obj.updatedAt = stmt.column_int64(8);
                out.push_back(std::move(obj));
            }
            return out;
        },
        result);
    if (!ok) {
        return {};
    }
    return result;
}

// ---------------------------------------------------------------------------
// deleteStorageObject
// ---------------------------------------------------------------------------
void StorageEngine::deleteStorageObject(
    int caller_player_id,
    const std::string& collection,
    const std::string& key) {
    // Owner-only: WHERE includes owner_id = caller. If the object belongs to
    // a different owner, 0 rows are affected (silent ignore + WARNING).
    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [caller_player_id, collection, key](Database& db) {
            Statement stmt = db.prepare(
                "DELETE FROM storage_objects"
                " WHERE collection = ? AND owner_id = ? AND key = ?;");
            if (!stmt.valid()) return;
            stmt.bind(1, collection);
            stmt.bind(2, caller_player_id);
            stmt.bind(3, key);
            DbResult r = stmt.step();
            if (r != DbResult::Done) {
                LOG_ERROR("storage") << "deleteStorageObject failed"
                                     << " collection=" << collection
                                     << " key=" << key;
                return;
            }
            if (db.changes() == 0) {
                // Section 6.1 void API convention: silent ignore + WARNING.
                LOG_WARN("storage") << "deleteStorageObject: no rows affected"
                                    << " (object not found or not owned)"
                                    << " collection=" << collection
                                    << " key=" << key
                                    << " caller=" << caller_player_id;
            }
        });
    if (pr == PostResult::Timeout) {
        LOG_ERROR("storage") << "deleteStorageObject timed out (queue full)"
                             << " collection=" << collection
                             << " key=" << key;
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("storage") << "deleteStorageObject skipped (db_io shutdown)"
                            << " collection=" << collection
                            << " key=" << key;
    }
}

// ---------------------------------------------------------------------------
// deleteStorageObjects
// ---------------------------------------------------------------------------
void StorageEngine::deleteStorageObjects(
    int caller_player_id,
    const std::string& collection,
    const std::vector<std::string>& keys) {
    if (keys.empty()) return;
    // Capture keys by value (async safety on timeout).
    PostResult pr = db_io_.post(DbTaskType::ImmediateSave,
        [caller_player_id, collection, keys](Database& db) {
            Statement stmt = db.prepare(
                "DELETE FROM storage_objects"
                " WHERE collection = ? AND owner_id = ? AND key = ?;");
            if (!stmt.valid()) return;
            int deleted = 0;
            for (const auto& k : keys) {
                stmt.reset_bindings();
                stmt.bind(1, collection);
                stmt.bind(2, caller_player_id);
                stmt.bind(3, k);
                DbResult r = stmt.step();
                if (r != DbResult::Done) {
                    LOG_ERROR("storage") << "deleteStorageObjects: delete failed"
                                         << " key=" << k;
                    continue;
                }
                deleted += db.changes();
            }
            if (deleted == 0) {
                LOG_WARN("storage") << "deleteStorageObjects: no rows affected"
                                    << " collection=" << collection
                                    << " key_count=" << keys.size()
                                    << " caller=" << caller_player_id;
            }
        });
    if (pr == PostResult::Timeout) {
        LOG_ERROR("storage") << "deleteStorageObjects timed out (queue full)"
                             << " collection=" << collection
                             << " key_count=" << keys.size();
    } else if (pr == PostResult::Shutdown) {
        LOG_WARN("storage") << "deleteStorageObjects skipped (db_io shutdown)"
                            << " collection=" << collection
                            << " key_count=" << keys.size();
    }
}

}  // namespace galaxy::core::storage
