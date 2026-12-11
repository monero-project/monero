# Monero Blockchain Utilities

Copyright (c) 2014-2024, The Monero Project

## Introduction

The blockchain utilities allow one to import and export the blockchain.

## Usage:

See also each utility's "--help" option.

### Export an existing blockchain database

`$ monero-blockchain-export`

This loads the existing blockchain and exports it to `$MONERO_DATA_DIR/export/blockchain.raw`

### Import the exported file

`$ monero-blockchain-import`

This imports blocks from `$MONERO_DATA_DIR/export/blockchain.raw` (exported using the
`monero-blockchain-export` tool as described above) into the current database.

Defaults: `--batch on`, verification on. `--batch-size` defaults to 20000 with verification disabled, 5000 with verification on (`100` on 32-bit platforms in both cases).

Batch size refers to number of blocks and can be adjusted for performance based on available RAM. With verification on, it is the threshold at which buffered blocks are verified and flushed; database batch transactions are only used when verification is disabled.

Verification should only be turned off if importing from a trusted blockchain.

If you encounter an error like "resizing not supported in batch mode", you can just re-run
the `monero-blockchain-import` command again, and it will restart from where it left off.

```bash
## use default settings to import blockchain.raw into database
$ monero-blockchain-import

## fast import with large batch size, verification off (trusted file only)
$ monero-blockchain-import --batch-size 20000 --dangerous-unverified-import

```

### Import options

`--input-file`
specifies input file path for importing

default: `<data-dir>/export/blockchain.raw`

`--block-stop`
stop at block number

`--dangerous-unverified-import`
disables verification of imported blocks; only use when importing from a trusted blockchain
