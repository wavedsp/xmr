# The dictionary of the translation popup, in ${XMR_DICTIONARY_DIR}:
# CC-CEDICT (cedict_ts.u8) and jieba's word counts (jieba_dict.txt), which
# rank its English lookups. xmr works without them, only cannot translate, so
# a failed download is a warning and is tried again at the next configure.
#
# MDBG republishes CC-CEDICT daily under one name, so there is no fixed hash
# to check: the archive is accepted when it unpacks and is a full dictionary.

set(XMR_DICTIONARY_DIR "${CMAKE_BINARY_DIR}/dictionary")
set(XMR_CEDICT_URL "https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.zip")
set(XMR_JIEBA_URL "https://raw.githubusercontent.com/fxsjy/jieba/dafc73425e618c1a0d562f84362b46bedf579bdb/jieba/dict.txt")
set(XMR_JIEBA_SHA256 "7197c3211ddd98962b036cdf40324d1ea2bfaa12bd028e68faa70111a88e12a8")

function(xmr_download url target result)
    file(DOWNLOAD "${url}" "${target}" STATUS status TLS_VERIFY ON TIMEOUT 120)
    list(GET status 0 code)
    if(code EQUAL 0)
        set(${result} TRUE PARENT_SCOPE)
    else()
        list(GET status 1 reason)
        message(WARNING "Cannot download ${url}: ${reason}")
        file(REMOVE "${target}")
        set(${result} FALSE PARENT_SCOPE)
    endif()
endfunction()

if(NOT EXISTS "${XMR_DICTIONARY_DIR}/cedict_ts.u8")
    set(archive "${CMAKE_BINARY_DIR}/cedict.zip")
    set(unpacked "${CMAKE_BINARY_DIR}/cedict-unpacked")
    xmr_download("${XMR_CEDICT_URL}" "${archive}" downloaded)
    if(downloaded)
        file(REMOVE_RECURSE "${unpacked}")
        file(MAKE_DIRECTORY "${unpacked}" "${XMR_DICTIONARY_DIR}")
        execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${archive}"
            WORKING_DIRECTORY "${unpacked}" RESULT_VARIABLE failed OUTPUT_QUIET ERROR_QUIET)
        set(size 0)
        if(EXISTS "${unpacked}/cedict_ts.u8")
            file(SIZE "${unpacked}/cedict_ts.u8" size)
        endif()
        if(NOT failed AND size GREATER 5000000)
            file(RENAME "${unpacked}/cedict_ts.u8" "${XMR_DICTIONARY_DIR}/cedict_ts.u8")
        else()
            message(WARNING "The CC-CEDICT download is not a dictionary; translation will be unavailable.")
        endif()
        file(REMOVE_RECURSE "${unpacked}")
        file(REMOVE "${archive}")
    endif()
endif()

if(NOT EXISTS "${XMR_DICTIONARY_DIR}/jieba_dict.txt")
    set(counts "${CMAKE_BINARY_DIR}/jieba_dict.txt")
    xmr_download("${XMR_JIEBA_URL}" "${counts}" downloaded)
    if(downloaded)
        file(SHA256 "${counts}" hash)
        if(hash STREQUAL XMR_JIEBA_SHA256)
            file(MAKE_DIRECTORY "${XMR_DICTIONARY_DIR}")
            file(RENAME "${counts}" "${XMR_DICTIONARY_DIR}/jieba_dict.txt")
        else()
            message(WARNING "jieba's word counts do not match their hash; they are left out.")
            file(REMOVE "${counts}")
        endif()
    endif()
endif()
