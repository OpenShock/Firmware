# The URL handling the HTTP client keys its connections and rate limits on (src/UrlParts.h).
idf_component_register(
  SRCS         "test_main.cpp"
               "test_urlparts.cpp"
  INCLUDE_DIRS "."
               "../../src"                 # UrlParts.h
  REQUIRES     unity
               host_support
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)
