// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <QObject>

// The web API's tests; the bodies and the script runner live in tst_webapi.cpp.
class TestWebApi final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void url();
    void url_data();
    void urlSetters();
    void urlSearchParams();
    void headers();
    void codecs();
    void structuredClone();
    void timers();
    void timerDelayClamps();
    void fetchGet();
    void fetchJsonAndBytes();
    void fetchPostBody();
    void fetchPostNoBody();
    void fetchForbiddenHeaders();
    void fetchRedirectFollowed();
    void fetchRedirectPostToGet();
    void fetchRedirectToDisallowedHost();
    void fetchDisallowedFirstUrl();
    void fetchSubdomainMatch();
    void fetchCancelRequest();
    void fetchAbortController();
    void fetchAbortBeforeStart();
    void fetchAbortWithReason();
    void fetchConnectionRefused();
    void fetchBodyOverLimit();
    void fetchRedirectCap();
    void fetchNonHttpScheme();
    void fetchEmptyAllowlist();
    void fetchUrlSearchParamsBody();
    void requestBodyFlows();
    void responseStatics();
    void eventTarget();
    void domException();
    void eventsAndFetchGlobalsPresent();
    void shutdownWithWorkInFlight();
};
