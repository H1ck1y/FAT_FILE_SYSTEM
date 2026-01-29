prognames = ['test_fs','simple_reader','simple_writer']
foreach p : prognames
  executable(p + '.x', p + '.c',
    include_directories : fs_inc,
    link_with: fs_lib)
endforeach
