// 不需要任何依赖的静态检查：脚本语法、JSON、同步字段编号。用法：node tools/check.mjs
import {spawnSync} from 'node:child_process'
import {readdirSync, readFileSync} from 'node:fs'
import {extname, join} from 'node:path'
import {fileURLToPath} from 'node:url'

const ROOT = fileURLToPath(new URL('..', import.meta.url))
const SCALARS = new Set(['int32', 'int64', 'string', 'bool'])
const problems = []

const files = (folder) => readdirSync(join(ROOT, folder), {withFileTypes: true, recursive: true})
  .filter((entry) => entry.isFile())
  .map((entry) => join(entry.parentPath, entry.name))

function checkScripts() {
  for (const path of files('mod')) {
    if (extname(path) === '.json') {
      try {
        JSON.parse(readFileSync(path, 'utf8'))
      } catch (error) {
        problems.push(`${path}: ${error.message}`)
      }
    }
    if (extname(path) !== '.js') continue
    const result = spawnSync(process.execPath, ['--input-type=module', '--check', '-'], {input: readFileSync(path)})
    if (result.status !== 0) problems.push(`${path}: ${result.stderr}`)
  }
}

/**
 * 两端的测试按行读这份文件，桌面端还按字段的先后编号，所以比 protoc 要求得更严：
 * 每行一个字段，编号从 1 开始连续（枚举从 0 开始），只用四种标量和文件里定义过的类型。
 */
function checkSyncFields() {
  const name = 'protocol/sync_data.proto'
  const lines = readFileSync(join(ROOT, name), 'utf8').split('\n').map((line) => line.replace(/\/\/.*/, '').trim())
  const types = new Set(lines.map((line) => /^(?:message|enum) (\w+) \{$/.exec(line)?.[1]).filter(Boolean))
  let block = null
  let next = 0
  lines.forEach((line, index) => {
    const report = (text) => problems.push(`${name}:${index + 1}: ${text}`)
    const start = /^(message|enum) (\w+) \{$/.exec(line)
    if (start) {
      block = start[1]
      next = block === 'enum' ? 0 : 1
    } else if (line === '}') {
      block = null
    } else if (block && line) {
      const field = block === 'enum' ? /^(\w+) = (\d+);$/.exec(line) : /^(?:optional |repeated )?(\w+) \w+ = (\d+);$/.exec(line)
      if (!field) return report('one plain field per line, please')
      if (Number(field[2]) !== next) report(`expected number ${next}, found ${field[2]}`)
      if (block === 'message' && !SCALARS.has(field[1]) && !types.has(field[1])) report(`unknown type ${field[1]}`)
      next = Number(field[2]) + 1
    }
  })
}

checkScripts()
checkSyncFields()
if (problems.length) {
  console.error(problems.join('\n'))
  process.exit(1)
}
console.log('ok')
