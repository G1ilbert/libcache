# NestJS example

This example shows two complementary uses of libcache from a NestJS app:

1. **`CacheMiddleware`** — drop-in HTTP cache for `GET` requests. Caches the
   full JSON response body keyed by URL.
2. **`UserService`** — service-layer cache. Caches per-id and per-collection
   reads; mutations invalidate the affected keys.

## Wiring it up

```ts
// app.module.ts
import { MiddlewareConsumer, Module, NestModule, RequestMethod } from '@nestjs/common';
import { CacheMiddleware } from './cache.middleware';
import { UserService } from './user.service';

@Module({
  providers: [UserService, CacheMiddleware],
  exports:   [UserService],
})
export class AppModule implements NestModule {
  configure(consumer: MiddlewareConsumer) {
    consumer
      .apply(CacheMiddleware)
      .forRoutes({ path: '*', method: RequestMethod.GET });
  }
}
```

## Build the binding first

```bash
cd libcache/bindings/node
npm install        # runs node-gyp rebuild
```

The resulting addon is loaded by `bindings/node/index.js`. From there the
`LRUCache` class is plain TypeScript-friendly JS.

## Verifying the cache is working

`CacheMiddleware` sets `X-Cache: HIT|MISS` on every response, and logs the
hit/miss ratio every 100 requests:

```
[CacheMiddleware] cache hits=183 misses=17 hitRate=91.5% evictions=0
```
