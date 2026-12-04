// SPDX-License-Identifier: MIT
// Run by the system JavaScript for Automation interpreter, not by Node.
ObjC.import('Foundation');
ObjC.bindFunction('proc_pidpath', ['int', ['int', 'void *', 'uint32_t']]);
ObjC.bindFunction('kill', ['int', ['int', 'int']]);

function run(args) {
  const [mode, paths, ...pids] = args;
  const expected = JSON.parse(paths);
  const buffer = $.NSMutableData.dataWithLength(4096);
  const found = [];
  for (const text of pids) {
    const pid = Number(text);
    const length = $.proc_pidpath(pid, buffer.mutableBytes, 4096);
    if (length <= 0) continue;
    const data = buffer.subdataWithRange($.NSMakeRange(0, length));
    const executable = ObjC.unwrap($.NSString.alloc.initWithDataEncoding(data, 4));
    if (!expected.includes(executable)) continue;
    if (mode === 'stop') $.kill(pid, 15);
    found.push(pid);
  }
  return JSON.stringify(found);
}
