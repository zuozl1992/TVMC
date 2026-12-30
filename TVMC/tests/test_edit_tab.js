'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const source = fs.readFileSync(
  path.join(__dirname, '../resources/qml/tabs/EditTab.qml'), 'utf8');

function extractFunction(name) {
  const match = source.match(new RegExp(`function ${name}\\([^\\n]*\\)\\s*\\{`));
  assert.ok(match, `missing ${name}`);
  const start = match.index;
  let depth = 1;
  let cursor = match.index + match[0].length;
  while (depth > 0 && cursor < source.length) {
    if (source[cursor] === '{') depth++;
    if (source[cursor] === '}') depth--;
    cursor++;
  }
  assert.equal(depth, 0, `unclosed ${name}`);
  return source.slice(start, cursor);
}

const channelData = [
  { id: 7, name: 'Zulu', channelId: '1' },
  { id: 42, name: 'Alpha', channelId: '2' }
];
let currentPage = 0;
const pageSize = 50;
let sortColumn = 2;
let sortAscending = true;
const updates = [];
const backend = {
  updateChannel(id, field, value) {
    updates.push({ id, field, value });
    return value !== 'reject';
  }
};

const sourceFunctions = ['getPageData', 'sortData', 'filterChannels', 'saveField']
  .map(extractFunction)
  .join('\n');
const run = new Function('channelData', 'currentPage', 'pageSize',
  'sortColumn', 'sortAscending', 'backend', `${sourceFunctions}
    sortData(channelData);
    let filteredChannels = filterChannels(channelData, '');
    const sorted = getPageData();
    filteredChannels = filterChannels(channelData, 'alpha');
    return {saveField, sorted, selected: getPageData()};`);
const { saveField, sorted, selected } = run(channelData, currentPage, pageSize,
  sortColumn, sortAscending, backend);

assert.equal(sorted[0].id, 42, 'sort should put Alpha first');
assert.deepEqual(selected.map(row => row.id), [42], 'the search should be case-insensitive');
assert.equal(saveField(selected[0], 'name', 'Alpha edited'), 'Alpha edited');
assert.deepEqual(updates[0], { id: 42, field: 'name', value: 'Alpha edited' });
assert.equal(channelData.find((channel) => channel.id === 7).name, 'Zulu',
  'the other row must remain unchanged');
assert.equal(saveField(selected[0], 'name', 'reject'), 'Alpha edited');
assert.equal(channelData.find((channel) => channel.id === 42).name, 'Alpha edited');
assert.equal(saveField(selected[0], 'name', 'Alpha edited'), 'Alpha edited');
assert.equal(updates.length, 2, 'unchanged values must not be written again');
console.log('EditTab sort/save regression passed');
