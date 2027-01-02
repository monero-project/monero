# Database sync mode

`monerod` stores the blockchain in an LMDB database. `--db-sync-mode` sets when new blocks are flushed to the disk. Flushing often is safe but slow. Flushing rarely is fast, but the database can be corrupted if the computer crashes or loses power before the data is on the disk.

## Default behavior

Without the option, `monerod` switches by itself:

- It starts in the mode `fast:async:250000000bytes`.
- When it is synchronized with the network, it switches to safe flushing.
- When it falls 5 or more blocks behind a peer, it switches back to fast flushing until it has caught up.

If you set `--db-sync-mode`, on the command line or in the config file, **this switching is turned off** and your mode is used all the time. This is also true if you set the same value as the default. For example, with `--db-sync-mode=fast:async:250000000bytes` the daemon stays in fast mode after it is synchronized.

So most users should not set this option. Set `safe` if the computer often loses power and the slower initial synchronization is acceptable.

## Format

```
--db-sync-mode=<mode>[:<sync|async>[:<number>[blocks|bytes]]]
```

### Mode

| Mode | Meaning |
|------|---------|
| `safe` | Every database transaction is flushed to the disk when it is committed. The other two parts are ignored. |
| `fast` | LMDB does not flush by itself (`MDB_NOSYNC`). `monerod` flushes after the given number of blocks or bytes. |
| `fastest` | Like `fast`, and the database is also written through a writable memory map (`MDB_WRITEMAP` and `MDB_MAPASYNC`). This is the least safe mode. |

### `sync` or `async`

Used when `monerod` flushes in the `fast` and `fastest` modes. The default is `async`.

- `sync`: block processing waits until the flush is finished.
- `async`: the flush runs in another thread and block processing continues.

### Number

How much is added before the next flush, in `blocks` or in `bytes` of block data. A number without a unit means blocks. If this part is missing, `fast` uses 1 block and `fastest` uses 100000 blocks (1000 on Windows).

### Examples

- `safe`
- `fast:sync:100blocks`: flush every 100 blocks and wait for it
- `fast:async:250000000bytes`: flush in the background after every 250 MB of blocks
- `fastest:async:1000`: flush in the background every 1000 blocks

## If the database is corrupted

`--db-salvage` opens the previous snapshot of the database instead of the latest one. It drops only the last transaction, so it helps when just the last write was damaged. It does not repair older pages and it does not rebuild the database.

If it does not help, delete the database (`lmdb/data.mdb` in the data directory) and synchronize again, or restore a backup of it. Make such a backup only while `monerod` is not running.
