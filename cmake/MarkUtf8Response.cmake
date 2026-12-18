# Short command lines do not need a response file.
if(EXISTS "${RSP}")
  file(READ "${RSP}" prefix LIMIT 3 HEX)
  if(NOT prefix MATCHES "^(efbbbf|fffe|feff)")
    file(READ "${RSP}" arguments)
    string(ASCII 239 187 191 bom)
    file(WRITE "${RSP}" "${bom}${arguments}")
  endif()
endif()
