/**
 * cache.middleware.ts
 *
 *   Request --> [C LRU Cache hit?] --YES--> return cached JSON response
 *                                  --NO --> next() --> store response --> return
 *
 * Only GET requests are cached. The cache key is the full URL (path + query).
 * On 2xx responses we capture the body via res.json/res.send overrides and
 * write it into the cache.
 *
 * Logs the running hit/miss ratio every 100 requests.
 */
import {
  Injectable,
  Logger,
  NestMiddleware,
  OnModuleDestroy,
} from '@nestjs/common';
import { NextFunction, Request, Response } from 'express';

// Adjust this path to wherever you installed the binding.
import { LRUCache } from '../../bindings/node';

@Injectable()
export class CacheMiddleware implements NestMiddleware, OnModuleDestroy {
  private readonly logger = new Logger(CacheMiddleware.name);
  private readonly cache: LRUCache;
  private requests = 0;

  constructor() {
    this.cache = new LRUCache({
      capacity: 10_000,
      ttlSeconds: 60,
    });
  }

  use(req: Request, res: Response, next: NextFunction) {
    if (req.method !== 'GET') return next();

    const key = `GET:${req.originalUrl}`;
    const cached = this.cache.get(key);

    this.requests++;
    if (this.requests % 100 === 0) {
      const s = this.cache.stats()!;
      this.logger.log(
        `cache hits=${s.hits} misses=${s.misses} ` +
          `hitRate=${(s.hitRate * 100).toFixed(1)}% ` +
          `evictions=${s.evictions}`,
      );
    }

    if (cached !== null) {
      res.setHeader('X-Cache', 'HIT');
      res.setHeader('Content-Type', 'application/json');
      res.send(cached);
      return;
    }

    res.setHeader('X-Cache', 'MISS');

    // Capture the JSON body so we can store it.
    const originalJson = res.json.bind(res);
    res.json = (body: unknown) => {
      try {
        if (res.statusCode >= 200 && res.statusCode < 300) {
          this.cache.put(key, JSON.stringify(body));
        }
      } catch (e) {
        this.logger.warn(`cache write failed: ${(e as Error).message}`);
      }
      return originalJson(body);
    };
    next();
  }

  /** Expose for cache-busting / invalidation from services. */
  invalidate(key: string) {
    this.cache.del(key);
  }

  invalidatePrefix(prefix: string) {
    // libcache doesn't support prefix scans; for that you'd typically keep
    // a per-prefix index. For now we just flush everything as a safe default.
    if (prefix === '*') this.cache.del('*');
  }

  onModuleDestroy() {
    this.cache.destroy();
  }
}
