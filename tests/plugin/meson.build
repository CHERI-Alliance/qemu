t = []
foreach i : ['bb', 'empty', 'insn', 'mem', 'syscall']
  m = shared_module(i, files(i + '.c'),
                    include_directories: '../../include/qemu',
                    dependencies: glib)
  t += m
  if i == 'mem'
    test_plugin_mem = m
  endif
endforeach
alias_target('test-plugins', t)
