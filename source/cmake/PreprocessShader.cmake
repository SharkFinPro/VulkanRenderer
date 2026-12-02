# Run with cmake -P. Writes the glslang preprocessed text of SHADER to OUTPUT, keeping #line directives, because
# glslangValidator -E prints to stdout and has no -o. Inputs: -DSHADER= -DINCLUDE_DIR= -DOUTPUT=
execute_process(
  COMMAND glslangValidator -E -I${INCLUDE_DIR} ${SHADER}
  OUTPUT_FILE ${OUTPUT}
  ERROR_VARIABLE preprocessErrors
  RESULT_VARIABLE preprocessResult
)

if (NOT preprocessResult EQUAL 0)
  file(REMOVE ${OUTPUT})
  message(FATAL_ERROR "Preprocessing ${SHADER} failed:\n${preprocessErrors}")
endif()
