<?php
/**
 * @file
 * The lists of sites and tasks, the overview made of them, and the search.
 *
 * One platform can hold some hundred sites and the queue's history a hundred
 * thousand tasks: numbers are counted by the database, and what is loaded are
 * the rows that are shown.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');

/**
 * How long a failed task is told of, in seconds, if none of its type ends well.
 */
define('HOSTING_API_FAILED_FOR', 2592000);

/**
 * How many tasks the overview reads back at most for what happened last.
 */
define('HOSTING_API_LOOK_BACK', 2000);

/**
 * GET sites: the sites the person may see, the newest first or by name.
 */
function hosting_api_list_sites($request) {
  // The permission of the panel's own list of sites.
  if (!user_access('view site')) {
    hosting_api_refuse('not_allowed');
  }
  $sent = $request['query'];
  $state = hosting_api_word($sent, 'state', array('attention', 'running', 'failed', 'disabled', 'newer'));
  $order = hosting_api_word($sent, 'order', array('newest', 'name', 'state'));
  $query = hosting_api_sites_query($sent);
  $totals = array('all' => hosting_api_count($query));
  foreach (array('running', 'failed', 'disabled') as $word) {
    $totals[$word] = hosting_api_count(hosting_api_sites_in_state(clone $query, $word));
  }
  $total = $totals['all'];
  if ($state !== NULL) {
    hosting_api_sites_in_state($query, $state);
    $total = isset($totals[$state]) ? $totals[$state] : hosting_api_count($query);
  }

  $query->fields('n', array('nid', 'vid', 'title', 'created'))
    ->fields('s', array('client', 'platform', 'profile', 'status', 'verified'));
  if ($order === 'name') {
    list($rows, $next) = hosting_api_page_by_name($query, $sent, 'n.title', 'n.nid');
  }
  else {
    list($rows, $next) = $order === 'state' ? hosting_api_page_by_state($query, $sent) : hosting_api_page_by_number($query, $sent);
  }
  return array('sites' => hosting_api_site_rows($rows), 'next' => $next, 'total' => $total, 'totals' => $totals);
}

/**
 * GET tasks: the tasks the person may see, the newest first, or by type or
 * status.
 */
function hosting_api_list_tasks($request) {
  // The permission of the panel's own lists of tasks.
  if (!user_access('access task logs')) {
    hosting_api_refuse('not_allowed');
  }
  $sent = $request['query'];
  $states = array(
    'waiting' => array(HOSTING_TASK_QUEUED),
    'running' => array(HOSTING_TASK_PROCESSING),
    'failed' => array(HOSTING_TASK_ERROR),
    // A task that was cancelled ends with a warning, as in the panel.
    'done' => array(HOSTING_TASK_SUCCESS, HOSTING_TASK_WARNING),
  );
  $state = hosting_api_word($sent, 'state', array_keys($states));
  $order = hosting_api_word($sent, 'order', array('newest', 'type', 'status'));
  $query = hosting_api_task_query();
  // "site" takes the number of a site alone, "object" that of a platform too.
  foreach (array('site' => array('site'), 'object' => array('site', 'platform')) as $name => $kinds) {
    $nid = hosting_api_number($sent, $name);
    if ($nid) {
      $object = node_load($nid);
      hosting_api_node($nid, $object && in_array($object->type, $kinds, TRUE) ? $object->type : 'site');
      $query->condition('t.rid', $nid);
    }
  }
  if (isset($sent['type'])) {
    if (!preg_match('/^[A-Za-z0-9_-]{1,64}$/D', $sent['type'])) {
      hosting_api_refuse('bad_request', 'The field type takes a type of task.');
    }
    $query->condition('t.task_type', $sent['type']);
  }
  $since = hosting_api_number($sent, 'since');
  if ($since) {
    $query->condition('n.created', $since, '>=');
  }
  if (hosting_api_word($sent, 'by', array('me'))) {
    if (_hosting_task_has_queued_by()) {
      $query->condition('t.queued_by', $GLOBALS['user']->name);
    }
    else {
      // Before the panel's database update has run nobody is written down.
      $query->where('1 = 0');
    }
  }

  // Few are not done, and they have an index. The done ones are the whole
  // history: their number may be a minute old.
  $totals = array_fill_keys(array_keys($states), 0);
  $count = clone $query;
  $count->condition('t.task_status', array(HOSTING_TASK_QUEUED, HOSTING_TASK_PROCESSING, HOSTING_TASK_ERROR), 'IN')
    ->fields('t', array('task_status'))->groupBy('t.task_status');
  $count->addExpression('COUNT(n.nid)', 'tasks');
  foreach ($count->execute() as $row) {
    foreach ($states as $word => $codes) {
      if (in_array($row->task_status, $codes)) {
        $totals[$word] += (int) $row->tasks;
      }
    }
  }
  $totals['done'] = hosting_api_tasks_done($query, $states['done'], array_diff_key($sent, array_flip(array('state', 'order', 'after', 'rows'))));
  if ($state !== NULL) {
    $query->condition('t.task_status', $states[$state], 'IN');
  }
  $query = hosting_api_task_columns($query);
  if ($order === 'type' || $order === 'status') {
    list($rows, $next) = hosting_api_page_by_word($query, $sent, $order === 'type' ? 't.task_type' : 't.task_status');
  }
  elseif (!empty($sent['site']) || !empty($sent['object']) || ($state !== NULL && $state !== 'done')) {
    list($rows, $next) = hosting_api_page_by_number($query, $sent);
  }
  else {
    // Nothing that leaves few rows by an index.
    $limit = hosting_api_row_limit($sent);
    $rows = hosting_api_newest_tasks($query, $limit + 1, hosting_api_number($sent, 'after'));
    $next = hosting_api_cut($rows, $limit);
    $next = $next ? (string) $next->nid : NULL;
  }
  return array(
    'tasks' => hosting_api_task_rows_facts($rows),
    'next' => $next,
    'total' => $state === NULL ? array_sum($totals) : $totals[$state],
    'totals' => $totals,
  );
}

/**
 * How many tasks of a list are done, for a long one counted once a minute.
 *
 * @param array $filters
 *   What the list was asked for, but for the state and the page.
 */
function hosting_api_tasks_done($query, $codes, $filters) {
  global $user;
  ksort($filters);
  // Another person, or the same one with other clients, has a number of their
  // own.
  $key = 'hosting_api:done:' . $user->uid . ':' . hash('sha256', serialize(array($filters, node_access_grants('view', $user))));
  // Those of one site or of one run are few, and a page waits for their end.
  $few = !empty($filters['site']) || !empty($filters['object']) || !empty($filters['since']);
  $kept = $few ? FALSE : cache_get($key);
  if ($kept && $kept->expire > REQUEST_TIME) {
    return (int) $kept->data;
  }
  $done = clone $query;
  $done = hosting_api_count($done->condition('t.task_status', $codes, 'IN'));
  if (!$few) {
    cache_set($key, $done, 'cache', REQUEST_TIME + 60);
  }
  return $done;
}

/**
 * The newest rows of a query that asks for tasks of the whole history.
 *
 * Asked for the newest of all of them, the database may begin with whatever this
 * person has a right to, the whole history of a large account. So it is asked for
 * the latest numbers first, and goes further back only when these are too few.
 */
function hosting_api_newest_tasks($query, $limit, $before = NULL) {
  $before = $before ? $before : 1 + (int) db_query('SELECT MAX(nid) FROM {node}')->fetchField();
  $rows = array();
  for ($span = 4000; $before > 0 && count($rows) < $limit; $span *= 5) {
    $some = clone $query;
    $some->condition('n.nid', $before, '<')->condition('n.nid', $before - $span, '>=');
    $rows = array_merge($rows, $some->orderBy('n.nid', 'DESC')->range(0, $limit - count($rows))->execute()->fetchAll());
    $before -= $span;
  }
  return $rows;
}

/**
 * GET overview: how many there are, what needs somebody, and what happened.
 */
function hosting_api_overview($request) {
  $sites = user_access('view site');
  $tasks = user_access('access task logs');
  $counts = array(
    'sites' => $sites ? hosting_api_count(hosting_api_sites_query()) : NULL,
    'platforms' => user_access('view platform') ? hosting_api_count(hosting_api_platforms_query()) : NULL,
    'clients' => user_access('view client') ? hosting_api_count(hosting_api_clients_query()) : NULL,
    'people' => hosting_api_page_is_open('admin/people') ? (int) db_query('SELECT COUNT(uid) FROM {users} WHERE uid <> 0')->fetchField() : NULL,
  );
  foreach (array('running' => HOSTING_TASK_PROCESSING, 'waiting' => HOSTING_TASK_QUEUED) as $word => $status) {
    $counts[$word] = $tasks ? hosting_api_count(hosting_api_task_query()->condition('t.task_status', $status)) : NULL;
  }
  module_load_include('inc', 'hosting_api', 'hosting_api.facts');
  return array(
    'counts' => $counts,
    'attention' => array_merge($sites && $tasks ? hosting_api_overview_failed() : array(), $sites ? hosting_api_overview_newer(5) : array()),
    'recent' => $tasks ? hosting_api_overview_recent() : array(),
    'last_backup' => $sites ? hosting_api_overview_last_backup() : NULL,
    'usage' => hosting_api_overview_usage(),
  );
}

/**
 * GET find: what has a text in its name, eight of each kind at most.
 *
 * What begins with it comes before what only has it somewhere.
 */
function hosting_api_find($request) {
  $text = hosting_api_search_text($request['query']);
  if ($text === NULL || trim($text) === '') {
    hosting_api_refuse('bad_request', 'The field name is needed: a part of a name.');
  }
  $found = array('sites' => array(), 'platforms' => array(), 'clients' => array());
  if (user_access('view site')) {
    $query = hosting_api_sites_query(array('name' => $text))->fields('n', array('nid', 'vid', 'title'))->fields('s', array('platform'));
    $rows = hosting_api_find_rows($query, $text, module_exists('hosting_alias') ? 'EXISTS (SELECT 1 FROM {hosting_site_alias} b WHERE b.vid = n.vid AND b.alias LIKE :other)' : '');
    $addresses = hosting_api_site_addresses($rows);
    foreach ($rows as $row) {
      $found['sites'][] = array(
        'nid' => (int) $row->nid,
        'name' => hosting_api_text($row->title),
        'address' => hosting_api_text($addresses[$row->vid]),
        'kind' => hosting_api_kind($row->platform),
      );
    }
  }
  if (user_access('view platform')) {
    $query = hosting_api_platforms_query()->condition('n.title', hosting_api_like($text), 'LIKE')->fields('n', array('nid', 'title'));
    foreach (hosting_api_find_rows($query, $text) as $row) {
      $found['platforms'][] = array('nid' => (int) $row->nid, 'name' => hosting_api_text($row->title), 'kind' => hosting_api_kind($row->nid));
    }
  }
  if (user_access('view client')) {
    $query = hosting_api_clients_query()->fields('n', array('nid', 'title'));
    $query->condition(db_or()->condition('n.title', hosting_api_like($text), 'LIKE')->condition('c.uname', hosting_api_like($text), 'LIKE'));
    foreach (hosting_api_find_rows($query, $text, 'c.uname LIKE :other') as $row) {
      $found['clients'][] = array('nid' => (int) $row->nid, 'name' => hosting_api_text($row->title));
    }
  }
  return $found;
}

/**
 * The first rows of a search, the best match first.
 *
 * @param string $other
 *   What is true of a row that has another name beginning with :other.
 */
function hosting_api_find_rows($query, $text, $other = '') {
  $args = array(':begins' => db_like($text) . '%', ':holds' => hosting_api_like($text));
  $ranks = 'WHEN n.title LIKE :begins THEN 0 ';
  if ($other !== '') {
    $ranks .= 'WHEN ' . $other . ' THEN 1 ';
    $args[':other'] = $args[':begins'];
  }
  $query->addExpression('CASE ' . $ranks . 'WHEN n.title LIKE :holds THEN 2 ELSE 3 END', 'match_rank', $args);
  return $query->orderBy('match_rank')->orderBy('n.title')->orderBy('n.nid')->range(0, 8)->execute()->fetchAll();
}

/**
 * The sites this person may see, under the filters of a request.
 */
function hosting_api_sites_query($sent = array()) {
  $query = db_select('node', 'n');
  $query->join('hosting_site', 's', 's.vid = n.vid');
  $query->condition('n.type', 'site')
    ->condition('n.status', NODE_PUBLISHED)
    ->condition('s.status', HOSTING_SITE_DELETED, '<>')
    ->addTag('node_access');
  foreach (array('client', 'platform', 'profile') as $name) {
    $nid = hosting_api_number($sent, $name);
    if ($nid) {
      $query->condition('s.' . $name, $nid);
    }
  }
  $kind = hosting_api_word($sent, 'kind', array_merge(array('drupal'), array_keys(hosting_api_kinds())));
  if ($kind !== NULL) {
    $platforms = array();
    foreach (db_query('SELECT DISTINCT platform FROM {hosting_site}')->fetchCol() as $nid) {
      if (hosting_api_kind($nid) === $kind) {
        $platforms[] = $nid;
      }
    }
    $query->condition('s.platform', $platforms ? $platforms : array(-1), 'IN');
  }
  $text = hosting_api_search_text($sent);
  if ($text !== NULL) {
    // The address a site is shown by is its own name or one of its aliases.
    $either = db_or()->condition('n.title', hosting_api_like($text), 'LIKE');
    if (module_exists('hosting_alias')) {
      $aliases = db_select('hosting_site_alias', 'a')->fields('a', array('vid'))->condition('a.alias', hosting_api_like($text), 'LIKE');
      $either->condition('n.vid', $aliases, 'IN');
    }
    $query->condition($either);
  }
  return $query;
}

/**
 * Leaves the sites of a query that are in one state.
 */
function hosting_api_sites_in_state($query, $state) {
  if ($state === 'disabled') {
    return $query->condition('s.status', HOSTING_SITE_DISABLED);
  }
  if ($state === 'newer') {
    module_load_include('inc', 'hosting_api', 'hosting_api.newer');
    return hosting_api_newer_only($query->condition('s.status', HOSTING_SITE_ENABLED));
  }
  $any = db_or();
  if ($state !== 'failed') {
    // One of its tasks runs, or waits to.
    $busy = db_select('hosting_task', 'bt')->fields('bt', array('rid'));
    $busy->join('node', 'bn', 'bn.vid = bt.vid');
    $busy->condition('bt.task_status', array(HOSTING_TASK_QUEUED, HOSTING_TASK_PROCESSING), 'IN');
    $any->condition('n.nid', $busy, 'IN');
  }
  if ($state !== 'running') {
    $failed = array_keys(hosting_api_failures());
    $any->condition('n.nid', $failed ? $failed : array(-1), 'IN');
  }
  return $query->condition($any);
}

/**
 * The platforms this person may see.
 */
function hosting_api_platforms_query() {
  $query = db_select('node', 'n');
  $query->join('hosting_platform', 'p', 'p.vid = n.vid');
  return $query->condition('n.type', 'platform')
    ->condition('n.status', NODE_PUBLISHED)
    ->condition('p.status', HOSTING_PLATFORM_DELETED, '<>')
    ->addTag('node_access');
}

/**
 * The clients this person may see.
 */
function hosting_api_clients_query() {
  $query = db_select('node', 'n');
  $query->join('hosting_client', 'c', 'c.vid = n.vid');
  return $query->condition('n.type', 'client')->addTag('node_access');
}

/**
 * How many rows a query has.
 */
function hosting_api_count($query) {
  return (int) $query->countQuery()->execute()->fetchField();
}

/**
 * Rows of sites as the list tells them.
 */
function hosting_api_site_rows($rows) {
  $named = array();
  $nids = array();
  $vids = array();
  foreach ($rows as $row) {
    array_push($named, $row->platform, $row->profile, $row->client);
    $nids[] = $row->nid;
    $vids[] = $row->vid;
  }
  $addresses = hosting_api_site_addresses($rows);
  hosting_api_read_objects($named);
  $aliases = array();
  if ($vids && module_exists('hosting_alias')) {
    // Those a person has set, as "aliases" of one site.
    $aliases = db_query('SELECT vid, COUNT(alias) FROM {hosting_site_alias} WHERE vid IN (:vids) AND automatic = 0 GROUP BY vid', array(':vids' => $vids))->fetchAllKeyed();
  }
  $tasks = user_access('access task logs') ? hosting_api_last_tasks($nids) : array();
  $failures = hosting_api_failures();
  module_load_include('inc', 'hosting_api', 'hosting_api.newer');
  $newer = hosting_api_newer_of($nids);
  $sites = array();
  foreach ($rows as $row) {
    $sites[] = array(
      'nid' => (int) $row->nid,
      'name' => hosting_api_text($row->title),
      'address' => hosting_api_text($addresses[$row->vid]),
      'status' => hosting_api_site_status($row->status),
      'kind' => hosting_api_kind($row->platform),
      'client' => hosting_api_reference($row->client),
      'platform' => hosting_api_reference($row->platform),
      'profile' => hosting_api_reference($row->profile),
      'aliases' => isset($aliases[$row->vid]) ? (int) $aliases[$row->vid] : 0,
      'created' => (int) $row->created,
      'verified' => hosting_api_time($row->verified),
      'task' => isset($tasks[$row->nid]) ? $tasks[$row->nid] : NULL,
      'failed' => isset($failures[$row->nid]) ? hosting_api_failed_task(reset($failures[$row->nid])) : NULL,
      'newer' => $row->status == HOSTING_SITE_ENABLED && isset($newer[$row->nid]) ? $newer[$row->nid]['release'] : NULL,
      'leftover' => hosting_site_is_leftover($row->nid),
    );
  }
  return $sites;
}

/**
 * The last task of each site of a list, keyed by the site's number.
 */
function hosting_api_last_tasks($nids) {
  if (!$nids) {
    return array();
  }
  // The one asked for last, as in every list: what waits behind one that runs.
  $last = db_query('SELECT MAX(nid) FROM {hosting_task} WHERE rid IN (:nids) GROUP BY rid', array(':nids' => $nids))->fetchCol();
  $tasks = array();
  if ($last) {
    $rows = hosting_api_task_columns(hosting_api_task_query())->condition('n.nid', $last, 'IN')->execute()->fetchAll();
    foreach (hosting_api_task_rows_facts($rows) as $i => $facts) {
      $tasks[$rows[$i]->rid] = $facts;
    }
  }
  return $tasks;
}

/**
 * What still counts as failed, of every site and platform.
 *
 * A task failed within the last 30 days, and none of the same type has ended
 * well there since. One that was cancelled never ran and ends nothing. Who may
 * hear of it is for the caller.
 *
 * @return array
 *   Keyed by the object's number and the type: the last such task, with its
 *   nid, rid and task_type, the newest first.
 */
function hosting_api_failures() {
  $failures = &drupal_static(__FUNCTION__);
  if (isset($failures)) {
    return $failures;
  }
  $failures = array();
  $last = array();
  // A task that never got as far as to run has no time of its own.
  $rows = db_query('SELECT t.vid, t.nid, t.rid, t.task_type FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid
    WHERE t.task_status = :failed AND (t.executed >= :since OR (t.executed IS NULL AND n.created >= :made)) ORDER BY t.vid', array(
      ':failed' => HOSTING_TASK_ERROR,
      ':since' => REQUEST_TIME - HOSTING_API_FAILED_FOR,
      ':made' => REQUEST_TIME - HOSTING_API_FAILED_FOR,
    ));
  foreach ($rows as $row) {
    $last[$row->rid . ' ' . $row->task_type] = $row->vid;
  }
  foreach (array_chunk($last, 500) as $vids) {
    $rows = db_query('SELECT f.nid, f.rid, f.task_type FROM {hosting_task} f WHERE f.vid IN (:vids) AND NOT EXISTS (
      SELECT 1 FROM {hosting_task} g
      WHERE g.rid = f.rid AND g.vid > f.vid AND g.task_type = f.task_type
      AND (g.task_status = :success OR (g.task_status = :warning AND g.executed > 0)))', array(
        ':vids' => $vids,
        ':success' => HOSTING_TASK_SUCCESS,
        ':warning' => HOSTING_TASK_WARNING,
      ));
    foreach ($rows as $row) {
      $failures[(int) $row->rid][$row->task_type] = $row;
    }
  }
  foreach (array_keys($failures) as $rid) {
    uasort($failures[$rid], 'hosting_api_newer');
  }
  return $failures;
}

/**
 * Sorts tasks, the newest first.
 */
function hosting_api_newer($a, $b) {
  return $a->nid == $b->nid ? 0 : ($a->nid < $b->nid ? 1 : -1);
}

/**
 * What a list says of a failed task; its number is for who may list tasks.
 */
function hosting_api_failed_task($row) {
  return array(
    'type' => $row->task_type,
    'title' => hosting_api_task_title('site', $row->task_type),
    'nid' => user_access('access task logs') ? (int) $row->nid : NULL,
  );
}

/**
 * What has failed on the sites this person may see, by type of task.
 *
 * A backup that failed on forty sites is one entry.
 */
function hosting_api_overview_failed() {
  $failures = hosting_api_failures();
  if (!$failures) {
    return array();
  }
  $sites = hosting_api_sites_query()->condition('n.nid', array_keys($failures), 'IN')->fields('n', array('nid'))->execute()->fetchCol();
  $types = array();
  foreach ($sites as $nid) {
    foreach ($failures[$nid] as $type => $row) {
      $types[$type][] = $row;
    }
  }
  foreach (array_keys($types) as $type) {
    usort($types[$type], 'hosting_api_newer');
  }
  // What failed on the most sites first, and of two alike the later one.
  uasort($types, function ($a, $b) {
    return count($a) === count($b) ? hosting_api_newer($a[0], $b[0]) : count($b) - count($a);
  });
  $types = array_slice($types, 0, 10, TRUE);
  $wanted = array();
  foreach ($types as $rows) {
    foreach (array_slice($rows, 0, 3) as $row) {
      $wanted[] = $row->nid;
    }
  }
  $tasks = array();
  if ($wanted) {
    $rows = hosting_api_task_columns(hosting_api_task_query())->condition('n.nid', $wanted, 'IN')->execute()->fetchAll();
    foreach (hosting_api_task_rows_facts($rows) as $facts) {
      $tasks[$facts['nid']] = $facts;
    }
  }
  $attention = array();
  foreach ($types as $type => $rows) {
    $latest = array();
    foreach (array_slice($rows, 0, 3) as $row) {
      if (isset($tasks[$row->nid])) {
        $latest[] = array('site' => hosting_api_reference($row->rid), 'task' => $tasks[$row->nid]);
      }
    }
    $attention[] = array(
      'why' => 'failed',
      'type' => (string) $type,
      'title' => hosting_api_task_title('site', $type),
      'count' => count($rows),
      'latest' => $latest,
    );
  }
  return $attention;
}

/**
 * The last eight things that happened, of what this person may see.
 *
 * Tasks of one type in a row that one person asked for are one, or a night's
 * backups of three hundred sites would be all there is to read. Of several the
 * task given is the last that failed, or else the last.
 */
function hosting_api_overview_recent() {
  $groups = array();
  $before = NULL;
  $seen = 0;
  $whole = FALSE;
  do {
    $limit = $seen ? 500 : 50;
    $rows = hosting_api_newest_tasks(hosting_api_task_columns(hosting_api_task_query()), $limit, $before);
    foreach ($rows as $row) {
      $before = $row->nid;
      $seen++;
      $who = isset($row->queued_by) ? $row->queued_by : '';
      $last = count($groups) - 1;
      if ($last < 0 || $groups[$last]['type'] !== $row->task_type || $groups[$last]['who'] !== $who) {
        if ($last === 7) {
          $whole = TRUE;
          break 2;
        }
        $groups[] = array('type' => $row->task_type, 'who' => $who, 'count' => 0, 'failed' => 0, 'last' => hosting_api_task_time($row), 'row' => $row);
        $last++;
      }
      $groups[$last]['count']++;
      $groups[$last]['first'] = (int) $row->created;
      if ($row->task_status == HOSTING_TASK_ERROR && $groups[$last]['failed']++ === 0) {
        $groups[$last]['row'] = $row;
      }
    }
  } while (count($rows) === $limit && $seen < HOSTING_API_LOOK_BACK);
  if ($groups && !$whole && count($rows) === $limit) {
    // Not read to its end: whether the next one belongs to it as well.
    $rest = hosting_api_newest_tasks(hosting_api_task_columns(hosting_api_task_query()), 1, $before);
    $last = count($groups) - 1;
    $groups[$last]['more'] = $rest && $rest[0]->task_type === $groups[$last]['type'] && (isset($rest[0]->queued_by) ? $rest[0]->queued_by : '') === $groups[$last]['who'];
  }

  $rows = array();
  foreach ($groups as $group) {
    $rows[] = $group['row'];
  }
  $recent = array();
  foreach (hosting_api_task_rows_facts($rows) as $i => $facts) {
    $recent[] = array(
      'type' => $facts['type'],
      'title' => $facts['title'],
      'count' => $groups[$i]['count'],
      'failed' => $groups[$i]['failed'],
      'first' => $groups[$i]['first'],
      'last' => $groups[$i]['last'],
      // The reading back ended inside it: "count" and "first" are the least.
      'more' => !empty($groups[$i]['more']),
      'task' => $facts,
    );
  }
  return $recent;
}

/**
 * When a task ran, or was asked for while it waits.
 */
function hosting_api_task_time($row) {
  return (int) ($row->task_status != HOSTING_TASK_QUEUED && $row->executed ? $row->executed : $row->created);
}

/**
 * When the last backup of a site this person may see was made.
 */
function hosting_api_overview_last_backup() {
  $query = hosting_api_sites_query();
  $query->join('hosting_site_backups', 'b', 'b.site = n.nid');
  $query->addExpression('MAX(b.timestamp)', 'latest');
  return hosting_api_time($query->execute()->fetchField());
}

/**
 * One page of a list, the newest first, and the bookmark of the next or NULL.
 */
function hosting_api_page_by_number($query, $sent) {
  $limit = hosting_api_row_limit($sent);
  $after = hosting_api_number($sent, 'after');
  if ($after) {
    $query->condition('n.nid', $after, '<');
  }
  $rows = $query->orderBy('n.nid', 'DESC')->range(0, $limit + 1)->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);
  return array($rows, $next ? (string) $next->nid : NULL);
}

/**
 * Reads one page of the sites as the panel's own list has them: the enabled
 * ones first, each kind by name.
 */
function hosting_api_page_by_state($query, $sent) {
  $limit = hosting_api_row_limit($sent);
  if (isset($sent['after'])) {
    $mark = array();
    if (!preg_match('/^([1-9][0-9]{0,9})-(-?[0-9])-(.{0,255})$/Dsu', $sent['after'], $mark)) {
      hosting_api_refuse('bad_request', 'The field after takes the value of "next" from the answer before.');
    }
    $query->condition(db_or()
      ->condition('s.status', $mark[2], '<')
      ->condition(db_and()->condition('s.status', $mark[2])->condition('n.title', $mark[3], '>'))
      ->condition(db_and()->condition('s.status', $mark[2])->condition('n.title', $mark[3])->condition('n.nid', $mark[1], '>')));
  }
  $rows = $query->orderBy('s.status', 'DESC')->orderBy('n.title')->orderBy('n.nid')->range(0, $limit + 1)->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);
  return array($rows, $next ? $next->nid . '-' . (int) $next->status . '-' . hosting_api_text($next->title) : NULL);
}

/**
 * One page of a list in the order of a column many rows share, the newest first
 * among those that are alike.
 *
 * @return array
 *   The rows, and the bookmark of the next page or NULL.
 */
function hosting_api_page_by_word($query, $sent, $column) {
  $limit = hosting_api_row_limit($sent);
  if (isset($sent['after'])) {
    $mark = array();
    if (!preg_match('/^([1-9][0-9]{0,9})-([A-Za-z0-9_-]{1,64})$/D', $sent['after'], $mark)) {
      hosting_api_refuse('bad_request', 'The field after takes the value of "next" from the answer before.');
    }
    $query->condition(db_or()
      ->condition($column, $mark[2], '>')
      ->condition(db_and()->condition($column, $mark[2])->condition('n.nid', $mark[1], '<')));
  }
  $rows = $query->orderBy($column)->orderBy('n.nid', 'DESC')->range(0, $limit + 1)->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);
  $name = substr(strrchr($column, '.'), 1);
  return array($rows, $next ? $next->nid . '-' . $next->$name : NULL);
}

/**
 * A field of the query that takes one of some words, or NULL without it.
 */
function hosting_api_word($sent, $name, $words) {
  if (!isset($sent[$name])) {
    return NULL;
  }
  if (!in_array($sent[$name], $words, TRUE)) {
    hosting_api_refuse('bad_request', 'The field ' . $name . ' takes one of these words: ' . implode(', ', $words) . '.');
  }
  return $sent[$name];
}

/**
 * The text a list is searched for, or NULL without one.
 */
function hosting_api_search_text($sent) {
  if (!isset($sent['name'])) {
    return NULL;
  }
  if (!drupal_validate_utf8($sent['name'])) {
    hosting_api_refuse('bad_request', 'The field name takes a text.');
  }
  return $sent['name'];
}

/**
 * A text as LIKE looks for it anywhere; a sign LIKE knows is an ordinary one.
 */
function hosting_api_like($text) {
  return '%' . db_like($text) . '%';
}
