/* JS facade around the N-API addon. Friendlier object-style API. */
'use strict';

const path = require('path');
const native = require(path.join(__dirname, 'build', 'Release', 'libcache_node.node'));

class LRUCache {
  /**
   * @param {object} opts
   * @param {number} opts.capacity     - max number of entries
   * @param {number} [opts.ttlSeconds] - default TTL (0 = never expire)
   */
  constructor({ capacity = 1024, ttlSeconds = 0 } = {}) {
    this._handle = native.createCache(capacity, ttlSeconds);
    this._destroyed = false;
  }

  put(key, value) {
    if (this._destroyed) return false;
    if (typeof value !== 'string') value = JSON.stringify(value);
    return native.put(this._handle, String(key), value);
  }

  get(key) {
    if (this._destroyed) return null;
    return native.get(this._handle, String(key));
  }

  /** Like get(), but JSON.parse's the result. Returns undefined on miss. */
  getJson(key) {
    const s = this.get(key);
    return s == null ? undefined : JSON.parse(s);
  }

  del(key)    { return this._destroyed ? false : native.del(this._handle, String(key)); }
  stats()     { return this._destroyed ? null  : native.stats(this._handle); }

  destroy() {
    if (this._destroyed) return;
    native.destroy(this._handle);
    this._destroyed = true;
  }
}

module.exports = { LRUCache };
