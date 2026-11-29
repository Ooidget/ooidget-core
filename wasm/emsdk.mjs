// Where emscripten's tools are: an emsdk's (--emsdk, else tools-emsdk beside the checkout), else the system's, found on PATH.
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const beside = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..', 'tools-emsdk')
const tools = emsdk => path.join(path.resolve(emsdk), 'upstream', 'emscripten')

// the command for a tool (emcc, em++, emnm); an emsdk that is named is used even when it is not there, so that the run says so
export function emTool (name, emsdk) {
  const file = process.platform === 'win32' ? `${name}.exe` : name
  const dir = emsdk ? tools(emsdk) : fs.existsSync(tools(beside)) ? tools(beside) : ''
  return path.join(dir, file)
}
