import {test} from 'node:test'
import assert from 'node:assert/strict'
test('headless test startup rejects a child that exits before opening its debug port',{timeout:10000},async()=>{
 const previous=process.env.CHROME;process.env.CHROME=process.execPath;
 const {startChrome}=await import('./helpers.mjs?exit-fixture');
 if(previous===undefined)delete process.env.CHROME;else process.env.CHROME=previous;
 await assert.rejects(startChrome(),/Chrome exited/);
});
