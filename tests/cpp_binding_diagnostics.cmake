# Compile deliberately invalid accessors. A compiler or header failure alone must not pass.
cmake_minimum_required(VERSION 3.25)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/invalid-bindings")
set(dir "${CMAKE_CURRENT_BINARY_DIR}/invalid-bindings")
file(WRITE "${dir}/invalid.fleck" [=[<Window xmlns="urn:sunfleck:v1" Model="Editor">
  <StackPanel>
    <TextBlock Text="{Binding profile.city}"/>
    <TextBlock Text="{Binding label}"/>
    <TextBox Text="{Binding name}"/>
    <Button Command="{Binding run}"/>
  </StackPanel>
</Window>
]=])
file(WRITE "${dir}/invalid.cpp" [=[#include "invalid.hpp"
class Editor {
public:
#if CHECK != 1
    struct Profile { int city; } profile;
#endif
#if CHECK != 2
    int label;
#endif
    int name() const { return 0; }
#if CHECK != 3
    void setName(int) {}
#endif
#if CHECK == 4
    void run(int, int) {}
#else
    void run() {}
#endif
};
void check(sunfleck::App& app, Editor& model) {
    sunfleck::generated::invalid::bind(app,model);
}
]=])
execute_process(COMMAND "${FLECKC}" --format cpp --symbol invalid invalid.fleck invalid.hpp
    WORKING_DIRECTORY "${dir}" COMMAND_ERROR_IS_FATAL ANY)
if(MSVC)
  if(MSVC_INCLUDES)
    set(ENV{INCLUDE} "${MSVC_INCLUDES}")
  endif()
  set(flags /nologo /std:c++20 /EHsc "/I${HEADERS}" /c)
else()
  set(flags -std=c++20 "-I${HEADERS}" -fsyntax-only)
endif()
foreach(expected "1;3;profile.city" "2;4;label" "3;5;name" "4;6;run")
  list(GET expected 0 code)
  list(GET expected 1 line)
  list(GET expected 2 path)
  execute_process(COMMAND "${CXX}" ${flags} "-DCHECK=${code}" invalid.cpp WORKING_DIRECTORY "${dir}"
      RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr)
  set(log "${stdout}${stderr}")
  if(result EQUAL 0 OR NOT log MATCHES "SFCPP00${code} [^\n]*invalid.fleck:${line}:[0-9]+ Editor[.]${path}:")
    message(FATAL_ERROR "Missing SFCPP00${code} for ${path}\n${log}")
  endif()
endforeach()
