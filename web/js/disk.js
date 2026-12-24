// Keeps what the machine writes to its disk from one visit to the next, in the browser's IndexedDB.
//
// Saved are only the blocks that differ from the disk image that comes with the page, and with them
// a fingerprint of that image: over any other image they would be garbage, and are thrown away.
//
// What must hold for the file system on it: its journal survives a power cut at any moment
// (docs/contracts/FS.md), so what is in the database must always be the disk as it was at one moment.
//   - A save copies every block written since the last one that is known to have been stored, all at
//     once, and stores them in a single transaction: all or nothing.
//   - Only one tab may save. Opening the disk gives the next number, its epoch, and closes the one
//     before: a save first adds the record that says "my epoch is closed", which fails, and undoes the
//     whole transaction, if that is there already. This takes no answer from the database, for which
//     there is no time when the page is going away.
// A failure stops the saving for good, and the database keeps the last moment that was stored.

const BLOCK = 16384; // bytes: large enough for few records, small enough not to store much for nothing
const SECTORS = BLOCK / 512;
const EVERY = 2000; // ms between saves; the kernel itself writes back after five seconds, or on `sync`
const PATIENCE = 5000; // ms for a database that never opens

// Tells images apart; it is no protection against somebody who wants two alike. (crypto.subtle would
// do as well, but pages served over plain http do not have it.)
export function fingerprint(bytes) {
  const words = new Uint32Array(bytes.buffer, bytes.byteOffset, bytes.length >> 2);
  let a = 0x811c9dc5;
  let b = 0x9e3779b9;
  for (let i = 0; i < words.length; i++) {
    a = Math.imul(a ^ words[i], 0x01000193);
    a ^= a >>> 15;
    b = Math.imul(b ^ words[i], 0x5bd1e995);
    b ^= b >>> 13;
  }
  const hex = (n) => (n >>> 0).toString(16).padStart(8, "0");
  return `${bytes.length}-${hex(a)}${hex(b)}`;
}

function connect() {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open("nand-to-doom", 1);
    const timer = setTimeout(() => reject(new Error("the browser's database does not answer")), PATIENCE);
    request.onupgradeneeded = () => {
      const db = request.result;
      db.createObjectStore("disks"); // name -> { image: fingerprint, epoch }
      db.createObjectStore("blocks"); // [name, number of the block] -> its bytes
      db.createObjectStore("closed"); // [name, epoch] of the tabs that may not save any more
    };
    request.onsuccess = () => {
      clearTimeout(timer);
      request.result.onversionchange = () => request.result.close();
      resolve(request.result);
    };
    request.onerror = () => {
      clearTimeout(timer);
      reject(request.error);
    };
  });
}

function finished(transaction) {
  return new Promise((resolve, reject) => {
    transaction.oncomplete = () => resolve();
    transaction.onabort = () => reject(transaction.error ?? new Error("the transaction was aborted"));
  });
}

export class SavedDisk {
  // `name` tells the disks of a site apart. Puts the saved blocks into `image`, or leaves it alone and
  // throws if the browser has no place for them.
  static async open(name, image) {
    const disk = new SavedDisk();
    disk.name = name;
    disk.image = fingerprint(image);
    disk.db = await connect();
    const { blocks, numbers } = await disk.claim();
    numbers.forEach(([, number], i) => image.set(blocks[i], number * BLOCK));
    disk.restored = numbers.length;
    return disk;
  }

  constructor() {
    this.replaced = false; // were there blocks of another image?
    this.unsaved = new Map(); // block written -> the save that was first to include it as it is now
    this.serial = 0; // of the last save started
    this.stored = 0; // saves known to be in the database
    this.under = 0; // saves on their way
    this.stopped = false;
  }

  // Become the tab that saves; with `erase`, on a disk as it comes with the page.
  async claim(erase = false) {
    const all = IDBKeyRange.bound([this.name], [this.name, []]);
    const tx = this.db.transaction(["disks", "blocks", "closed"], "readwrite");
    const [disks, blocks, closed] = ["disks", "blocks", "closed"].map((s) => tx.objectStore(s));
    const done = finished(tx);
    const before = disks.get(this.name);
    let found;
    let numbers;
    before.onsuccess = () => {
      const { image, epoch } = before.result ?? { image: this.image, epoch: 0 };
      closed.put(0, [this.name, epoch]);
      this.epoch = epoch + 1;
      disks.put({ image: this.image, epoch: this.epoch }, this.name);
      const other = image !== this.image;
      const count = blocks.count(all);
      count.onsuccess = () => {
        this.replaced = other && count.result > 0;
        if (erase || other) blocks.delete(all);
        found = blocks.getAll(all);
        numbers = blocks.getAllKeys(all);
      };
    };
    await done;
    return { blocks: found.result, numbers: numbers.result };
  }

  // Save what `machine` writes from now on. `failed(error)` is called at most once: no more is saved.
  watch(machine, failed) {
    this.machine = machine;
    this.failed = failed;
    setInterval(() => {
      if (!this.under) this.save();
    }, EVERY);
    // The last chances to save: which of these come, and in which order, depends on the browser.
    document.addEventListener("visibilitychange", () => {
      if (document.hidden) this.save();
    });
    addEventListener("pagehide", () => this.save());
  }

  // The promise never fails: it is for whoever wants to wait.
  save() {
    if (this.stopped) return Promise.resolve();
    const serial = this.serial + 1;
    for (const sector of this.machine.takeDirty()) this.unsaved.set(Math.floor(sector / SECTORS), serial);
    if (!this.unsaved.size) return Promise.resolve();
    this.serial = serial;
    this.under++;
    let done;
    try {
      const tx = this.db.transaction(["blocks", "closed"], "readwrite");
      done = finished(tx);
      try {
        const [blocks, closed] = [tx.objectStore("blocks"), tx.objectStore("closed")];
        closed.add(0, [this.name, this.epoch]);
        closed.delete([this.name, this.epoch]);
        for (const number of this.unsaved.keys()) blocks.put(this.machine.diskBlock(number * BLOCK, BLOCK), [this.name, number]);
        tx.commit?.(); // or it might wait for answers that a page going away does not get
      } catch (error) {
        tx.abort();
        done.catch(() => {});
        throw error;
      }
    } catch (error) {
      done = Promise.reject(error);
    }
    return done.then(() => {
      this.stored++;
      for (const [number, last] of this.unsaved) if (last <= serial) this.unsaved.delete(number);
    }, (error) => this.stop(error)).finally(() => { this.under--; });
  }

  stop(error) {
    if (this.stopped) return;
    this.stopped = true;
    this.failed?.(error);
  }

  // Forget all that was written, here and in whatever other tab is saving. Nothing is saved after this.
  async erase() {
    this.stopped = true;
    await this.claim(true);
  }
}

// What to tell the user about the error that stopped the saving.
export function reason(error) {
  if (error?.name === "ConstraintError") return "this computer is open in another tab, which keeps the disk now";
  if (error?.name === "QuotaExceededError") return "the browser has no more room for it";
  return `the browser says: ${error?.message || error?.name || error}`;
}
