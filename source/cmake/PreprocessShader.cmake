# Run with cmake -P. Writes the glslang preprocessed text of SHADER to OUTPUT, because glslangValidator -E prints to
# stdout and has no -o. Inputs: -DSHADER= -DINCLUDE_DIR= -DOUTPUT=
#
# The #line directives are dropped: with them, glslang -gVS points every debug line at the original files, whose text
# it doesn't embed, so profilers would have no source to show. Without them the one flattened source holds the text
# and owns every line.
execute_process(
  COMMAND glslangValidator -E -I${INCLUDE_DIR} ${SHADER}
  OUTPUT_VARIABLE preprocessed
  ERROR_VARIABLE preprocessErrors
  RESULT_VARIABLE preprocessResult
)

if (NOT preprocessResult EQUAL 0)
  file(REMOVE ${OUTPUT})
  message(FATAL_ERROR "Preprocessing ${SHADER} failed:\n${preprocessErrors}${preprocessed}")
endif()

string(REGEX REPLACE "(^|\n)#line [^\n]*" "\\1" preprocessed "${preprocessed}")
file(WRITE ${OUTPUT} "${preprocessed}")
