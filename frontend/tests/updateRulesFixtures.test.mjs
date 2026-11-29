// Shared with the C port (src/update_rules.c, tests/run_update_rules_tests.py):
// the payload API must answer "is there an update" exactly like the UI.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { compareVersions } from '../src/utils/versions.js';
import { getPayloadStatus } from '../src/utils/payloadStatus.js';

const fixtures = JSON.parse(readFileSync(new URL('../../tests/fixtures/update_status_cases.json', import.meta.url)));
const SOURCE = 'https://example.com/payloads.json';

test('compareVersions matches the shared cases', () => {
  for (const c of fixtures.compare) {
    assert.equal(compareVersions(c.a, c.b, c.last_update_a, c.last_update_b), c.expected,
      `compareVersions(${JSON.stringify([c.a, c.b, c.last_update_a, c.last_update_b])})`);
  }
});

test('payload status matches the shared cases', () => {
  for (const c of fixtures.status) {
    const payload = { id: 'demo', name: 'demo', filename: 'demo.elf', ...c.catalog };
    const items = [{ kind: 'repo', id: 'demo', source_url: SOURCE, ...c.installed }];
    const { status } = getPayloadStatus({ payload, srcUrl: SOURCE, items });
    assert.equal(status, c.expected, JSON.stringify(c));
  }
});
