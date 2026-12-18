// storage/storage_engine.hpp
//
// Structured key-value storage engine (section 5.3 of server_design.md).
//
// Provides collection/key/owner-organised blob storage with permission
// control and optimistic concurrency. Intended for game saves, card
// collections, equipment data, and other non-core player data.
//
// Threading model (section 5.3):
//   * All storage APIs must be called on the global strand.
//   * Write operations are posted to the db_io thread; writeStorageObject
//     blocks until db_io executes the write and returns the version-check
//     result (sync write via post_sync_write, ImmediateSave policy).
//   * Read operations are sync-blocking via post_read (section 5.2: read
//     APIs are sync-blocking under WAL, micro-to-millisecond).
//   * Delete operations are async fire-and-forget (void API convention,
//     section 6.1: silent ignore + WARNING on failure).
//
// Permission model (section 5.3):
//   0 = OWNER_READ   - only the owner can read
//   1 = OWNER_WRITE  - owner can read/write
//   2 = PUBLIC_READ  - owner can read/write, others can read
//   3 = PUBLIC_WRITE - anyone can read/write
//
// The ownerId for writeStorageObject is always the caller's playerId.
// readStorageObject checks permission: PUBLIC_READ (2) or above, or caller
// is the owner. deleteStorageObject is owner-only (WHERE owner_id = caller).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "galaxy_export.h"

namespace galaxy::core::db { class DbIoThread; }

namespace galaxy::core::storage {

// Permission levels (section 5.3).
//
// No GALAXY_API here on purpose. An enum is a pure type: it emits no symbols,
// so there is nothing to export, and GCC/MinGW only honours dllexport on
// functions, variables and classes — on an enum it emits
//     warning: 'dllexport' attribute ignored [-Wattributes]
// which -Werror turns into a build failure. (On Linux the visibility
// attribute is silently ignored, which is why this only surfaced on Windows.)
enum StoragePermission : int {
    OwnerRead  = 0,
    OwnerWrite = 1,
    PublicRead = 2,
    PublicWrite = 3,
};

// One storage object row (section 6.1 struct StorageObject).
struct GALAXY_API StorageObject {
    int64_t id = 0;
    std::string collection;
    std::string key;
    int ownerId = 0;
    std::vector<uint8_t> value;
    int permission = 0;
    int64_t version = 0;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

// Hard limits (section 5.3).
constexpr size_t kStorageMaxValueBytes = 1024 * 1024;  // 1 MB
constexpr size_t kStorageMaxCollectionLen = 64;   // collection name length cap
constexpr size_t kStorageMaxKeyLen = 256;         // key length cap
constexpr int kStorageListLimitCap = 100;

// The storage engine. Constructed with a reference to the DbIoThread that
// owns the database connection. The caller's playerId is passed explicitly
// to each method; the IGalaxyService layer (step 6) extracts it from the
// call context.
class GALAXY_API StorageEngine {
public:
    explicit StorageEngine(galaxy::core::db::DbIoThread& db_io);

    StorageEngine(const StorageEngine&) = delete;
    StorageEngine& operator=(const StorageEngine&) = delete;

    // Write or overwrite an object.
    // * New object: ownerId is set to caller_player_id.
    // * Existing object owned by the caller: updated in place (ownerId stays
    //   the caller; permission is taken from the call).
    // * Otherwise, if exactly one PUBLIC_WRITE (3) object owned by another
    //   player exists under (collection, key), that object is updated in
    //   place: ownerId is preserved and permission is forced to PublicWrite
    //   (3) regardless of the argument (problem 9). Multiple such candidates
    //   are ambiguous (WARN + false).
    // expected_version = -1: skip version check (upsert).
    // expected_version >= 0: verify current version matches; return false
    //   on mismatch (error 5002, section 5.3). Returns true on success.
    // Sync-blocking via post_sync_write (ImmediateSave policy).
    bool writeStorageObject(int caller_player_id,
                            const std::string& collection,
                            const std::string& key,
                            const std::vector<uint8_t>& value,
                            int permission, int64_t expected_version);

    // Read a single object. Framework checks permission: PUBLIC_READ (2) or
    // above, or caller is the owner. Returns true on success (out_value is
    // populated), false if not found or permission denied.
    // Sync-blocking via post_read.
    bool readStorageObject(int caller_player_id,
                           const std::string& collection,
                           int owner_id, const std::string& key,
                           std::vector<uint8_t>& out_value);

    // Batch read multiple objects for the same owner. Permission check
    // applied per object (same as readStorageObject). Returns only objects
    // that exist and pass the permission check.
    // Sync-blocking via post_read.
    std::vector<StorageObject> readStorageObjects(
        int caller_player_id,
        const std::string& collection,
        int owner_id,
        const std::vector<std::string>& keys);

    // Paginated list of objects for an owner in a collection. limit is
    // capped at kStorageListLimitCap (100); values above are truncated and
    // a WARNING is logged (section 5.3). cursor is the id of the last
    // object from the previous page (0 for the first page). Returns fewer
    // than `limit` entries when the end is reached.
    // Permission filter (section 5.3): objects with permission < PublicRead
    // (i.e. OWNER_READ / OWNER_WRITE) are only visible to the owner; a
    // non-owner caller never sees private objects.
    // Sync-blocking via post_read.
    std::vector<StorageObject> listStorageObjects(
        int caller_player_id,
        const std::string& collection,
        int owner_id, int limit, int64_t cursor);

    // Delete a single object. Owner-only: the WHERE clause includes
    // owner_id = caller_player_id. Void API convention (section 6.1):
    // silent ignore + WARNING if the object does not exist.
    // Async fire-and-forget via post (ImmediateSave policy).
    void deleteStorageObject(int caller_player_id,
                             const std::string& collection,
                             const std::string& key);

    // Batch delete. Same owner-only semantics as deleteStorageObject.
    // Async fire-and-forget via post (ImmediateSave policy).
    void deleteStorageObjects(int caller_player_id,
                              const std::string& collection,
                              const std::vector<std::string>& keys);

private:
    galaxy::core::db::DbIoThread& db_io_;
};

}  // namespace galaxy::core::storage
