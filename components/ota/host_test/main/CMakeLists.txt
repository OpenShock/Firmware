# The update task's decisions (src/UpdatePolicy.h). OtaUpdateManager.cpp itself needs app_update and the network.
idf_component_register(
  SRCS         "test_main.cpp"
               "test_update_policy.cpp"
  INCLUDE_DIRS "."
               "../../src"                 # UpdatePolicy.h
               "../../../common/include"   # enums/OtaUpdateStep.h, util/FunctionRef.h
  REQUIRES     unity
               host_support
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)
