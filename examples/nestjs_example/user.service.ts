/**
 * user.service.ts
 *
 * Service-layer caching using libcache directly (independent of the HTTP
 * middleware). The two layers can coexist: the middleware caches whole
 * response bodies; this service caches denormalized DB results so other
 * code paths benefit too.
 *
 * Cache keys:
 *   findAll()      -> "users:all"
 *   findOne(id)    -> "user:{id}"
 *
 * Mutations invalidate the affected keys.
 */
import { Injectable, OnModuleDestroy } from '@nestjs/common';

import { LRUCache } from '../../bindings/node';

export interface User {
  id: number;
  name: string;
  email: string;
}

@Injectable()
export class UserService implements OnModuleDestroy {
  private readonly cache = new LRUCache({
    capacity: 5_000,
    ttlSeconds: 30,
  });

  // Replace this with your real ORM / repository.
  private db: Map<number, User> = new Map([
    [1, { id: 1, name: 'Alice',   email: 'alice@example.com'   }],
    [2, { id: 2, name: 'Bob',     email: 'bob@example.com'     }],
    [3, { id: 3, name: 'Charlie', email: 'charlie@example.com' }],
  ]);

  async findAll(): Promise<User[]> {
    const cached = this.cache.getJson('users:all');
    if (cached) return cached as User[];

    const rows = Array.from(this.db.values());
    this.cache.put('users:all', rows);
    return rows;
  }

  async findOne(id: number): Promise<User | null> {
    const key = `user:${id}`;
    const cached = this.cache.getJson(key);
    if (cached) return cached as User;

    const row = this.db.get(id) ?? null;
    if (row) this.cache.put(key, row);
    return row;
  }

  async create(user: Omit<User, 'id'>): Promise<User> {
    const id = Math.max(0, ...this.db.keys()) + 1;
    const created: User = { id, ...user };
    this.db.set(id, created);
    this.cache.del('users:all');
    return created;
  }

  async update(id: number, patch: Partial<Omit<User, 'id'>>): Promise<User | null> {
    const current = this.db.get(id);
    if (!current) return null;
    const next = { ...current, ...patch };
    this.db.set(id, next);
    this.cache.del(`user:${id}`);
    this.cache.del('users:all');
    return next;
  }

  async delete(id: number): Promise<boolean> {
    const removed = this.db.delete(id);
    if (removed) {
      this.cache.del(`user:${id}`);
      this.cache.del('users:all');
    }
    return removed;
  }

  onModuleDestroy() {
    this.cache.destroy();
  }
}
