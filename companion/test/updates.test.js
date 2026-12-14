'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const updates = require('../lib/updates');

function release(assets, extra = {}) {
  return {
    tag_name: 'v1.0.5',
    html_url: 'https://github.com/martinsuii/Picodeck/releases/tag/v1.0.5',
    published_at: '2026-01-02T03:04:05Z',
    assets: assets.map((name) => ({
      name,
      browser_download_url: 'https://example.test/' + name,
    })),
    ...extra,
  };
}

function fakeFetch(payload, status = 200) {
  let calls = 0;
  return {
    fn: async () => {
      calls++;
      return {
        ok: status >= 200 && status < 300,
        status,
        json: async () => payload,
      };
    },
    calls: () => calls,
  };
}

test('parses companion versions from asset names', () => {
  assert.equal(updates.parseAssetVersion('PicoDeckCompanion-android-1.4.2.apk'), '1.4.2');
  assert.equal(updates.parseAssetVersion('picodeckcompanion-android-1.4.apk'), '1.4');
  assert.equal(updates.parseAssetVersion('PicoDeckCompanion-1.1.1-desktop-src.tar.gz'), null);
  assert.equal(updates.parseAssetVersion('PicoDeckCompanion-android-1.4.2-debug.apk'), null);
});

test('compareVersions compares numeric parts', () => {
  assert.equal(updates.compareVersions('1.2.0', '1.10.0'), -1);
  assert.equal(updates.compareVersions('1.10.0', '1.10'), 0);
  assert.equal(updates.compareVersions('2.0.0', '1.99.99'), 1);
  assert.throws(() => updates.compareVersions('bogus', '1.0.0'));
});

test('extractUpdateInfo picks the highest companion APK and ignores launcher tags', () => {
  const info = updates.extractUpdateInfo(
    release([
      'PicoDeck-1.0.5-update.uf2',
      'PicoDeckCompanion-1.1.1-desktop-src.tar.gz',
      'PicoDeckCompanion-android-1.1.1.apk',
      'PicoDeckCompanion-android-1.3.0.apk',
    ])
  );
  assert.equal(info.latestVersion, '1.3.0');
  assert.equal(info.assetName, 'PicoDeckCompanion-android-1.3.0.apk');
  assert.equal(info.releaseTag, 'v1.0.5');
  assert.equal(info.releaseUrl, 'https://github.com/martinsuii/Picodeck/releases/tag/v1.0.5');
});

test('checkForUpdate reports available and up-to-date results with cache', async () => {
  updates.clearCache();
  const f = fakeFetch(release(['PicoDeckCompanion-android-1.2.0.apk']));
  let now = 1000000;
  const r1 = await updates.checkForUpdate({
    currentVersion: '1.1.1',
    fetchImpl: f.fn,
    now: () => now,
  });
  assert.equal(r1.updateAvailable, true);
  assert.equal(r1.latestVersion, '1.2.0');
  assert.equal(r1.cached, false);

  now += 1000;
  const r2 = await updates.checkForUpdate({
    currentVersion: '1.1.1',
    fetchImpl: f.fn,
    now: () => now,
  });
  assert.equal(r2.cached, true);
  assert.equal(f.calls(), 1);

  const r3 = await updates.checkForUpdate({
    currentVersion: '1.2.0',
    fetchImpl: f.fn,
    now: () => now + 1,
    cache: false,
  });
  assert.equal(r3.updateAvailable, false);
  assert.equal(f.calls(), 2);
});

test('checkForUpdate handles HTTP errors, rate limits and missing assets', async () => {
  updates.clearCache();
  await assert.rejects(
    () => updates.checkForUpdate({
      currentVersion: '1.1.1',
      fetchImpl: fakeFetch({}, 403).fn,
      cache: false,
    }),
    /rate limit/i
  );
  await assert.rejects(
    () => updates.checkForUpdate({
      currentVersion: '1.1.1',
      fetchImpl: fakeFetch(release(['PicoDeck-1.0.5-update.uf2'])).fn,
      cache: false,
    }),
    /no companion APK/i
  );
  await assert.rejects(
    () => updates.checkForUpdate({
      currentVersion: '1.1.1',
      fetchImpl: async () => { throw new Error('offline'); },
      cache: false,
    }),
    /could not reach github/i
  );
});
