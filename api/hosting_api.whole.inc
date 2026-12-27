<?php
/**
 * @file
 * A whole platform at once through the panel interface: "Upgrade all sites" and
 * "Migrate Sites".
 *
 * Which site can go where is judged by the panel's own functions, the same its
 * pages ask, and the same rows are left in the queue.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');
module_load_include('inc', 'hosting_api', 'hosting_api.list');
module_load_include('inc', 'hosting_api', 'hosting_api.task');
module_load_include('inc', 'hosting_api', 'hosting_api.bulk');
module_load_include('inc', 'hosting_migrate', 'hosting_migrate.batch');

/**
 * The most sites that are named for one reason to stay.
 */
define('HOSTING_API_WHOLE_NAMES', 100);

/**
 * How many sites one call compares with another platform, and for how many
 * seconds it goes on: a site with many packages takes a third of one.
 */
define('HOSTING_API_WHOLE_COMPARED', 100);
define('HOSTING_API_WHOLE_SECONDS', 3);

/**
 * GET platforms/<nid>/upgrade-all: where the sites of a platform could go, how
 * many are ready for each, and why the others stay.
 */
function hosting_api_whole_upgrade_read($request) {
  $platform = hosting_api_whole_upgrade_platform($request);
  $account = $GLOBALS['user'];
  $judged = array('sites' => array(), 'hidden' => 0, 'targets' => array());
  $build = NULL;
  $why = hosting_tasks_extra_drupal_upgrade_all_why($platform, $account);
  if ($why === '') {
    $judged = hosting_tasks_extra_drupal_upgrade_all_judge($platform, $account);
    if ($judged['hidden']) {
      $why = 'this platform holds sites this account cannot see';
    }
    else {
      $build = hosting_api_whole_upgrade_build($platform);
      if (!$judged['targets'] && !$build) {
        $why = 'no newer platform these sites could be upgraded onto is in this account';
      }
    }
  }
  $targets = array();
  // The one with most ready sites first, then the newest, as in the dialog.
  uasort($judged['targets'], '_hosting_tasks_extra_drupal_upgrade_all_targets_order');
  foreach ($judged['targets'] as $nid => $target) {
    $targets[] = array(
      'platform' => hosting_api_reference($nid),
      'release' => hosting_api_text($target['release']),
      'goes' => (int) $target['ready'],
      'stays' => hosting_api_whole_upgrade_stays($target['verdicts'], $judged['sites']),
    );
  }
  return array(
    'platform' => hosting_api_reference($platform->nid),
    'sites' => $why === '' ? count($judged['sites']) : NULL,
    'why' => $why === '' ? NULL : hosting_api_whole_sentence($why),
    'targets' => $targets,
    'build' => $build,
    'last_run' => hosting_api_whole_last_run($platform),
  );
}

/**
 * POST platforms/<nid>/upgrade-all: locks the platform and queues an Upgrade
 * for each of its sites that is ready, all of them or none.
 *
 * With "build" in place of a platform's number a newer version of this one is
 * built first, and its sites are queued once that is kept.
 */
function hosting_api_whole_upgrade_start($request) {
  $platform = hosting_api_whole_upgrade_platform($request);
  $body = $request['body'];
  $to = isset($body['to']) ? $body['to'] : NULL;
  if ($to === 'build') {
    return hosting_api_whole_upgrade_start_build($platform, array_diff_key($body, array('to' => TRUE)));
  }
  if (!is_int($to) || $to < 1) {
    hosting_api_refuse('invalid', '', array('to' => 'This has to be the number of a platform, or the word build.'));
  }
  $idle = array();
  foreach (array_keys(array_diff_key($body, array('to' => TRUE))) as $name) {
    $idle[$name] = 'This does nothing unless a new platform is built.';
  }
  if ($idle) {
    hosting_api_refuse('invalid', '', $idle);
  }
  $result = hosting_tasks_extra_drupal_upgrade_all_enqueue($platform->nid, $to, $GLOBALS['user']);
  if (!$result['queued']) {
    // The panel began to move meanwhile, or its own words say why.
    hosting_api_check_takes_changes();
    hosting_api_refuse('not_allowed', hosting_api_whole_sentence($result['why']));
  }
  $left_out = array();
  foreach ($result['refused'] as $nid => $why) {
    $left_out[] = array('site' => hosting_api_reference($nid), 'why' => hosting_api_whole_sentence($why));
  }
  return array(
    'object' => $platform->nid,
    'task' => $result['rollup'],
    'data' => array(
      'queued' => count($result['queued']),
      'left_out' => $left_out,
      'since' => REQUEST_TIME,
      // It is queued whole: the tasks of a run know of each other.
      'next' => NULL,
    ),
  );
}

/**
 * Has a newer version of a platform built first, through the panel's dialog.
 */
function hosting_api_whole_upgrade_start_build($platform, $sent) {
  $fields = hosting_api_whole_build_fields();
  $sent = hosting_api_form_sent($sent, $fields);
  $values = hosting_api_form_values($sent, $fields);
  $values['parameters']['target_platform'] = 'build';
  $known = hosting_available_tasks('platform');
  $state = hosting_api_form_submit('hosting_task_confirm_form', array(clone $platform, 'drupal_upgrade_all'), $values, $known['drupal_upgrade_all']['title'], $sent, $fields);
  $mode = isset($state['values']['parameters']['build_mode']) ? $state['values']['parameters']['build_mode'] : '';
  $idle = array();
  foreach (hosting_api_whole_build_uses() as $name => $way) {
    if (isset($sent[$name]) && $mode !== $way) {
      $idle[$name] = 'This does nothing unless build_mode is ' . $way . '.';
    }
  }
  if ($idle) {
    hosting_api_refuse('invalid', '', $idle);
  }
  $said = hosting_api_form_warnings();
  $task = hosting_task_outstanding($platform->nid, 'platform_successor');
  if (!$task) {
    hosting_api_check_takes_changes();
    hosting_api_refuse('not_allowed', implode(' ', $said));
  }
  return array(
    'object' => $platform->nid,
    'task' => $task,
    'data' => array(
      'queued' => 0,
      'left_out' => array(),
      'since' => REQUEST_TIME,
      'next' => NULL,
      // The build: the sites are judged and queued at its end.
      'task' => hosting_api_task_facts(node_load($task)),
    ),
  );
}

/**
 * The platform a call about an upgrade names, if this person can have one here.
 */
function hosting_api_whole_upgrade_platform($request) {
  $platform = hosting_api_node($request['args'][0], 'platform');
  if (!hosting_api_whole_upgrade_is_there($platform)) {
    hosting_api_refuse('not_allowed', function_exists('hosting_tasks_extra_drupal_upgrade_all_judge') && user_access('create drupal_upgrade_all task') && node_access('update', $platform)
      ? 'Upgrade all sites is for platforms of Drupal 10 and later.' : '');
  }
  return $platform;
}

/**
 * Whether "Upgrade all sites" can be begun on a platform, by what the panel
 * asks to draw its button: no site is judged for this.
 *
 * @return array|null
 *   'open' and 'why' not; NULL where the platform has no such task or this
 *   person none.
 */
function hosting_api_whole_upgrade_state($platform) {
  if (!hosting_api_whole_upgrade_is_there($platform)) {
    return NULL;
  }
  $why = hosting_tasks_extra_drupal_upgrade_all_why($platform, $GLOBALS['user']);
  if ($why === '' && !hosting_tasks_extra_drupal_upgrade_all_task_access($platform, 'drupal_upgrade_all')) {
    $why = 'no enabled site is on this platform';
  }
  return array('open' => $why === '', 'why' => $why === '' ? NULL : hosting_api_whole_sentence($why));
}

/**
 * Whether a platform has "Upgrade all sites" at all for this person.
 */
function hosting_api_whole_upgrade_is_there($platform) {
  if (!function_exists('hosting_tasks_extra_drupal_upgrade_all_judge') || hosting_api_is_panel_platform($platform)
    || !user_access('create drupal_upgrade_all task') || !node_access('update', $platform)) {
    return FALSE;
  }
  $release = hosting_tasks_extra_platform_release($platform);
  return $release !== '' && version_compare($release, '10', '>=') && !hosting_tasks_extra_platform_is_foreign($platform->nid);
}

/**
 * Whether "Migrate Sites" can be begun on a platform.
 *
 * @return array|null
 *   As hosting_api_whole_upgrade_state().
 */
function hosting_api_whole_move_state($platform) {
  if (hosting_api_is_panel_platform($platform) || !hosting_task_type_access($platform, 'migrate')) {
    return NULL;
  }
  $why = NULL;
  if (!db_query_range('SELECT 1 FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.platform = :nid AND s.status = :enabled AND s.verified > 0', 0, 1, array(':nid' => $platform->nid, ':enabled' => HOSTING_SITE_ENABLED))->fetchField()) {
    $why = 'This platform does not have any sites that can be migrated.';
  }
  elseif (!array_diff_key(hosting_api_whole_move_others(), hosting_api_platform_panels(), array($platform->nid => 1))) {
    $why = 'There are no alternate platforms to migrate to.';
  }
  return array('open' => $why === NULL, 'why' => $why);
}

/**
 * The sites that stay, by the reason, the most frequent one first.
 *
 * @param array $verdicts
 *   What the panel says of each site, keyed by its number.
 * @param array $names
 *   The names of the sites.
 */
function hosting_api_whole_upgrade_stays($verdicts, $names) {
  $stays = array();
  foreach ($verdicts as $nid => $verdict) {
    if ($verdict['ready']) {
      continue;
    }
    $why = $verdict['why'];
    if (!isset($stays[$why])) {
      $stays[$why] = array('why' => hosting_api_whole_sentence($why), 'count' => 0, 'sites' => array());
    }
    if ($stays[$why]['count']++ < HOSTING_API_WHOLE_NAMES) {
      // Who may ask this sees every site of the platform.
      $stays[$why]['sites'][] = array('nid' => (int) $nid, 'name' => hosting_api_text($names[$nid]));
    }
  }
  uasort($stays, function ($a, $b) {
    return $b['count'] - $a['count'];
  });
  return array_values($stays);
}

/**
 * The fields for building a newer version first, or NULL where none can be.
 *
 * The choice the panel's dialog has below the platforms, under its rules.
 */
function hosting_api_whole_upgrade_build($platform) {
  $build = hosting_tasks_extra_drupal_upgrade_all_build_why($platform, $GLOBALS['user']);
  $source = $build['why'] === '' ? hosting_tasks_extra_platform_successor_source($platform) : '';
  if (!is_array($source)) {
    return NULL;
  }
  $refused = hosting_tasks_extra_platform_successor_refused($platform, $source);
  if ((($source['template'] && count($refused) === 4) || !empty($source['shell'])) && !hosting_tasks_extra_platform_successor_lock_offer($platform, $source)['open']) {
    return NULL;
  }
  $offer = hosting_api_form_offer(hosting_api_whole_build_fields(), hosting_api_form_look('hosting_api_whole_build_form', array($platform, $source, $refused)));
  $uses = hosting_api_whole_build_uses();
  $modes = in_array('build_mode', array_map(function ($facts) {
    return $facts['name'];
  }, $offer));
  foreach ($offer as $i => $facts) {
    $offer[$i]['only_with'] = array(array('name' => 'to', 'value' => 'build'));
    if ($modes && isset($uses[$facts['name']])) {
      $offer[$i]['only_with'][] = array('name' => 'build_mode', 'value' => $uses[$facts['name']]);
    }
  }
  return array('fields' => $offer);
}

/**
 * The part of the panel's dialog that builds a newer version, by itself.
 *
 * The whole dialog judges every site again.
 */
function hosting_api_whole_build_form($form, &$form_state, $platform, $source, $refused) {
  return array('parameters' => array('#tree' => TRUE) + hosting_tasks_extra_platform_successor_fields_form($platform, $source, 'build_', array(), $refused));
}

/**
 * What a caller may send for a build, and where the dialog has it.
 */
function hosting_api_whole_build_fields() {
  $of = function ($name, $kind, $words = array()) {
    return array('parameters][' . $name, $kind) + ($words ? array('words' => drupal_map_assoc($words)) : array());
  };
  return array(
    'build_mode' => $of('build_mode', 'choice', array('patch', 'minor', 'major', 'version', 'lock')),
    'build_version' => $of('build_version', 'text'),
    'build_scope' => $of('build_scope', 'choice', array('core', 'contrib', 'full')),
    'build_level' => $of('build_level', 'choice', array('patch', 'minor')),
    'build_security' => $of('build_security', 'yes'),
    'build_name' => $of('build_name', 'text'),
  );
}

/**
 * The fields of a build that one way of building uses and no other.
 */
function hosting_api_whole_build_uses() {
  return array('build_version' => 'version', 'build_scope' => 'lock', 'build_level' => 'lock', 'build_security' => 'lock');
}

/**
 * How the last such run of a platform went, or NULL when there was none.
 */
function hosting_api_whole_last_run($platform) {
  $text = hosting_tasks_extra_drupal_upgrade_all_line($platform);
  if ($text === '') {
    return NULL;
  }
  $run = hosting_tasks_extra_drupal_upgrade_all_counts($platform->nid);
  $facts = array(
    // As the platform's page has it. It also speaks of a build that comes
    // first, or that came to nothing.
    'text' => hosting_api_task_words($text),
    'started' => $run ? hosting_api_time($run['time']) : NULL,
    'going_on' => $run ? $run['open'] : FALSE,
  );
  foreach (array('upgraded', 'running', 'waiting', 'failed', 'not started') as $what) {
    $facts[str_replace(' ', '_', $what)] = $run ? $run['counts'][$what] : 0;
  }
  return $facts;
}

/**
 * GET platforms/<nid>/move-sites: some of its sites, compared with another
 * platform.
 */
function hosting_api_whole_move_read($request) {
  $platform = hosting_api_whole_move_platform($request);
  $sent = $request['query'];
  $to = isset($sent['to']) && preg_match('/^[1-9][0-9]{0,9}$/D', $sent['to']) ? (int) $sent['to'] : 0;
  if (!hosting_api_whole_move_is_open($platform, $to)) {
    hosting_api_refuse('bad_request', 'The field to takes the number of a platform the sites can go to.');
  }
  $query = hosting_api_whole_move_query($platform);
  $total = hosting_api_count($query);
  $query->fields('n', array('nid', 'title'));
  list($rows, $next) = hosting_api_page_by_name($query, array_intersect_key($sent, array('after' => TRUE)), 'n.title', 'n.nid', HOSTING_API_WHOLE_COMPARED);
  $sites = array();
  $start = microtime(TRUE);
  foreach ($rows as $row) {
    if ($sites && microtime(TRUE) - $start > HOSTING_API_WHOLE_SECONDS) {
      $next = $last->nid . '-' . hosting_api_text($last->title);
      break;
    }
    $last = $row;
    $judged = hosting_migrate_platform_judge(node_load($row->nid), $to, $platform->nid);
    $sites[] = array(
      'site' => array('nid' => (int) $row->nid, 'name' => hosting_api_text($row->title)),
      'may' => $judged['passed'],
      'why' => $judged['why'] === '' ? NULL : $judged['why'],
      'upgrades' => (int) $judged['status']['upgrade'],
      'warnings' => (int) $judged['status']['missing'],
      'errors' => (int) $judged['status']['error'],
    );
  }
  return array(
    'platform' => hosting_api_reference($platform->nid),
    'to' => hosting_api_reference($to),
    'sites' => $sites,
    'next' => $next,
    'total' => $total,
  );
}

/**
 * POST platforms/<nid>/move-sites: queues a Migrate for each of some sites of a
 * platform.
 *
 * One finished task on the platform stands for the whole run and says of each
 * site what became of it: what the first call gives as "record" the next ones
 * send, so that a run in several calls has one.
 */
function hosting_api_whole_move_start($request) {
  $platform = hosting_api_whole_move_platform($request);
  $body = $request['body'];
  $wrong = array();
  $to = isset($body['to']) ? $body['to'] : NULL;
  if (!is_int($to) || !hosting_api_whole_move_is_open($platform, $to)) {
    $wrong['to'] = 'This has to be the number of a platform the sites can go to.';
  }
  $nids = isset($body['sites']) ? $body['sites'] : NULL;
  if (!is_array($nids) || !$nids || array_values($nids) !== $nids || array_filter($nids, 'is_int') !== $nids) {
    $wrong['sites'] = 'This has to be a list of numbers.';
  }
  elseif (count($nids) > HOSTING_API_BULK_SITES) {
    $wrong['sites'] = 'At most ' . HOSTING_API_BULK_SITES . ' at once.';
  }
  $after = isset($body['next']) ? $body['next'] : '0';
  if (!is_string($after) || !preg_match('/^(?:0|[1-9][0-9]{0,9})$/D', $after)) {
    $wrong['next'] = 'This takes the value of "next" from the answer before.';
  }
  $record = NULL;
  if (!$wrong && isset($body['record'])) {
    $record = hosting_api_whole_move_record($platform, $to, $body['record']);
    if (!$record) {
      $wrong['record'] = 'This takes the value of "record" from the first answer of the same run.';
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }

  $start = microtime(TRUE);
  $queued = 0;
  $left_out = array();
  $next = NULL;
  // In the order they were sent: the queue takes them in it. To go on, the same
  // list is sent again with how many of it were seen to.
  foreach (array_values(array_unique($nids)) as $i => $nid) {
    if ($i < (int) $after) {
      continue;
    }
    if ($i > (int) $after && microtime(TRUE) - $start > HOSTING_API_BULK_SECONDS) {
      $next = (string) $i;
      break;
    }
    $site = $nid > 0 ? node_load($nid) : FALSE;
    $why = hosting_api_whole_move_refusal($platform, $site, $to);
    if ($why === '') {
      if (!$record) {
        $record = hosting_add_task($platform->nid, 'migrate', array('target_platform' => $to), HOSTING_TASK_SUCCESS);
        if (!is_object($record) || empty($record->nid)) {
          hosting_api_check_takes_changes();
          hosting_api_refuse('not_allowed', implode(' ', hosting_api_form_warnings()));
        }
      }
      $done = hosting_migrate_platform_queue($site, $to, hosting_site_get_domain($site->title), $record->vid);
      $said = hosting_api_form_warnings();
      if ($done['task']) {
        $queued++;
        continue;
      }
      $why = $done['why'] !== '' ? $done['why'] : ($said ? implode(' ', $said) : 'The panel did not queue it.');
    }
    $left_out[] = array(
      'site' => $site && $site->type === 'site' && node_access('view', $site) ? hosting_api_reference($nid) : array('nid' => $nid, 'name' => NULL),
      'why' => $why,
    );
  }
  return array(
    'object' => $platform->nid,
    'task' => $record ? $record->nid : 0,
    'data' => array(
      'queued' => $queued,
      'left_out' => $left_out,
      'since' => REQUEST_TIME,
      'next' => $next,
      'record' => $record ? (int) $record->nid : NULL,
    ),
  );
}

/**
 * The platform a call to move sites names, if this person may do that here.
 */
function hosting_api_whole_move_platform($request) {
  $platform = hosting_api_node($request['args'][0], 'platform');
  if (hosting_api_is_panel_platform($platform) || !hosting_task_type_access($platform, 'migrate')) {
    hosting_api_refuse('not_allowed');
  }
  return $platform;
}

/**
 * Whether the page offers a platform to this person for the sites of another.
 *
 * The one the panel runs on is no place for them, whatever the page says.
 */
function hosting_api_whole_move_is_open($platform, $to) {
  $others = hosting_api_whole_move_others();
  if ($to == $platform->nid || !isset($others[$to])) {
    return FALSE;
  }
  $target = node_load($to);
  return $target && !hosting_api_is_panel_platform($target);
}

/**
 * The platforms the page of "Migrate Sites" lists for this person.
 */
function hosting_api_whole_move_others() {
  return function_exists('_hosting_get_allowed_platforms') ? _hosting_get_allowed_platforms() : _hosting_get_enabled_platforms();
}

/**
 * The sites of a platform its page would compare, those this person may see.
 */
function hosting_api_whole_move_query($platform) {
  return hosting_api_sites_query()
    ->condition('s.platform', $platform->nid)
    ->condition('s.status', HOSTING_SITE_ENABLED)
    ->condition('s.verified', 0, '>');
}

/**
 * The task that stands for a run this person began, or FALSE.
 */
function hosting_api_whole_move_record($platform, $to, $nid) {
  $task = is_int($nid) && $nid > 0 ? node_load($nid) : FALSE;
  $right = $task && $task->type === 'task' && $task->task_type === 'migrate' && $task->rid == $platform->nid && $task->uid == $GLOBALS['user']->uid
    && $task->task_status == HOSTING_TASK_SUCCESS && isset($task->task_args['target_platform']) && $task->task_args['target_platform'] == $to
    // A day later it is another run.
    && $task->created > REQUEST_TIME - 86400;
  return $right ? $task : FALSE;
}

/**
 * Why no Migrate is queued for this site of the platform now, or ''.
 */
function hosting_api_whole_move_refusal($platform, $site, $to) {
  if (!$site || $site->type !== 'site' || !node_access('view', $site)) {
    return 'There is no such site.';
  }
  if ($site->platform != $platform->nid) {
    return 'The site is not on this platform.';
  }
  // Another change of the same site goes first. Let go at the request's end.
  if (!hosting_api_try_lock('hosting_api:object:' . $site->nid)) {
    return 'Something else is being changed about this site at the moment.';
  }
  $judged = hosting_migrate_platform_judge($site, $to, $platform->nid);
  return $judged['why'];
}

/**
 * A reason of the panel as a sentence.
 */
function hosting_api_whole_sentence($why) {
  return rtrim(drupal_ucfirst(hosting_api_task_words($why)), '.') . '.';
}
