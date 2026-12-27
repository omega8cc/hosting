<?php
/**
 * @file
 * Platforms through the panel interface: the list, one of them, and making and
 * changing one.
 *
 * A change goes through the panel's own form, built and submitted as the
 * person. The form has the fields of every way to build a platform side by side
 * and drops those of the ways that were not chosen without a word: here they
 * are refused by their names.
 *
 * A server is a name in an answer. The platform the panel runs on stands in the
 * list and is changed by nobody here.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');
module_load_include('inc', 'hosting_api', 'hosting_api.list');

/**
 * How much of a codebase another one has to hold to be a newer version of it.
 */
define('HOSTING_API_SAME_CODEBASE', 0.9);

/**
 * GET platforms: the platforms this person may see, by name.
 */
function hosting_api_platform_list($request) {
  // The permission of the panel's own list of platforms.
  if (!user_access('view platform')) {
    hosting_api_refuse('not_allowed');
  }
  $sent = $request['query'];
  $newest = hosting_api_word($sent, 'order', array('name', 'newest')) === 'newest';
  $query = hosting_api_platform_filtered($sent);
  $total = hosting_api_count($query);
  $query->fields('n', array('nid', 'vid', 'title', 'created'))->fields('p', array('publish_path', 'verified', 'status', 'makefile'));
  list($rows, $next) = $newest ? hosting_api_page_by_number($query, $sent) : hosting_api_page_by_name($query, $sent, 'n.title', 'n.nid');
  return array('platforms' => hosting_api_platform_rows($rows), 'next' => $next, 'total' => $total);
}

/**
 * GET platforms/<nid>: one platform, and what this person may change of it.
 */
function hosting_api_platform_read($request) {
  $platform = hosting_api_node($request['args'][0], 'platform');
  $answer = array('platform' => hosting_api_platform_facts($platform));
  if (hosting_api_word($request['query'], 'with', array('actions'))) {
    module_load_include('inc', 'hosting_api', 'hosting_api.task');
    $answer['actions'] = hosting_api_task_available(array('address' => 'platforms/%/tasks/available', 'args' => array($platform->nid), 'query' => array()));
    unset($answer['actions']['platform']);
  }
  return $answer;
}

/**
 * GET options/platform: what the form for a new platform asks.
 */
function hosting_api_platform_options($request) {
  hosting_api_platform_check_may_create();
  return array('fields' => hosting_api_platform_offer(NULL));
}

/**
 * POST platforms: a new platform. Its first Verify waits in the queue
 * afterwards, and builds what has to be built.
 */
function hosting_api_platform_create($request) {
  hosting_api_platform_check_may_create();
  $sent = hosting_api_platform_sent($request['body'], 'own_folder');
  $title = isset($sent['name']) ? trim($sent['name']) : '';
  $values = array();
  if (!isset($sent['path']) && $title !== '') {
    // The page's own script makes it of the name in the same way.
    $controls = hosting_api_form_look('platform_node_form', array(hosting_api_platform_blank()));
    if (isset($controls['publish_path']['#machine_name'])) {
      $rule = $controls['publish_path']['#machine_name'];
      $made = preg_replace('@' . $rule['replace_pattern'] . '@', $rule['replace'], drupal_strtolower($title));
      $values['publish_path'] = substr($made, 0, $controls['publish_path']['#maxlength']);
    }
  }
  try {
    $nid = hosting_api_platform_submit(hosting_api_platform_blank(), $sent, $values);
  }
  catch (HostingApiRefusal $e) {
    throw $e;
  }
  catch (Exception $e) {
    // The panel refuses by an exception what its form cannot know: a platform
    // made this moment has the name.
    if ($title !== '' && db_query('SELECT nid FROM {hosting_context} WHERE name = :name', array(':name' => 'platform_' . _hosting_platform_context_name($title)))->fetchField()) {
      hosting_api_refuse('name_taken', '', array('name' => 'Another platform has this name.'));
    }
    throw $e;
  }
  return hosting_api_platform_done($nid, FALSE);
}

/**
 * POST platforms/<nid>: changes the fields that are sent and leaves the others.
 *
 * A Verify waits in the queue afterwards, as after every save of the form.
 */
function hosting_api_platform_edit($request) {
  $platform = hosting_api_node($request['args'][0], 'platform');
  $nid = $platform->nid;
  if (hosting_api_is_panel_platform($platform)) {
    hosting_api_refuse('not_allowed', 'The panel\'s own platform is not changed here.');
  }
  if (!hosting_api_page_is_open('node/' . $nid . '/edit')) {
    hosting_api_refuse('not_allowed');
  }
  module_load_include('inc', 'hosting_api', 'hosting_api.site');
  hosting_api_site_check_no_task($nid);
  $body = $request['body'];
  hosting_api_check_revision($body, hosting_api_platform_revision($platform), function () use ($platform) {
    return hosting_api_platform_editable($platform);
  });
  unset($body['revision']);
  $sent = hosting_api_platform_sent($body, hosting_api_platform_way($platform), $platform);
  $waiting = hosting_task_queued_nid($nid, 'verify');
  hosting_api_platform_submit($platform, $sent);
  $done = hosting_api_platform_done($nid, $waiting);
  // A task that has started since holds the platform as it was and would put it
  // back: asked again as late as can be.
  hosting_api_site_check_no_task($nid);
  return $done;
}

/**
 * GET platforms/<nid>/webhook: the address a Git service calls after a push.
 *
 * For who may change the platform, as its form shows it.
 */
function hosting_api_platform_webhook($request) {
  module_load_include('inc', 'hosting_api', 'hosting_api.facts');
  $platform = hosting_api_node($request['args'][0], 'platform');
  if (!hosting_api_platform_is_open($platform)) {
    hosting_api_refuse('not_allowed');
  }
  $controls = hosting_api_form_look('platform_node_form', array(clone $platform));
  if (!isset($controls['git][pull_url'])) {
    hosting_api_refuse('not_found');
  }
  return hosting_api_webhook($platform->nid, $controls['git][pull_url']['#value']);
}

/**
 * POST platforms/<nid>/remove-record: takes the record of a platform that is
 * deleted out of the panel.
 */
function hosting_api_platform_remove_record($request) {
  $platform = hosting_api_node($request['args'][0], 'platform');
  $state = hosting_api_platform_record($platform);
  if (!$state) {
    hosting_api_refuse('not_allowed');
  }
  if (!$state['open']) {
    hosting_api_refuse('not_allowed', $state['why']);
  }
  hosting_api_check_confirm($request['body'], $platform->title);
  module_load_include('inc', 'node', 'node.pages');
  hosting_api_form_submit('node_delete_confirm', array($platform), array(), t('Delete'), array(), array());
  if (db_query('SELECT nid FROM {node} WHERE nid = :nid', array(':nid' => $platform->nid))->fetchField()) {
    throw new Exception('The delete form removed no platform and gave no reason.');
  }
  return array('object' => $platform->nid, 'task' => 0, 'data' => array('removed' => TRUE));
}

/**
 * POST platforms/tasks: queues a task for each of some platforms, or for all a
 * list has, as the panel's own list has it.
 */
function hosting_api_platform_bulk($request) {
  module_load_include('inc', 'hosting_api', 'hosting_api.bulk');
  $types = hosting_api_platform_bulk_types();
  if (!$types) {
    hosting_api_refuse('not_allowed');
  }
  return hosting_api_bulk_run($request['body'], 'platform', $types, 'hosting_api_platform_bulk_listed', 'hosting_api_platform_bulk_refusal');
}

/**
 * The tasks this person can start on several platforms.
 *
 * What the panel's list of platforms offers them, of what they may start on
 * one: the list itself asks nobody that.
 */
function hosting_api_platform_bulk_types() {
  $types = array();
  foreach (user_access('view platform') ? array('delete', 'dlock', 'dunlock', 'lock', 'unlock', 'verify') : array() as $type) {
    // The list asks for the permission to run each action.
    if (user_access('create ' . $type . ' task') && (!module_exists('actions_permissions') || user_access('execute hosting_platform_' . $type . '_action'))) {
      $types[] = $type;
    }
  }
  return $types;
}

/**
 * The numbers of the platforms a list has under some filters, the lowest first.
 *
 * @param int $expect
 *   How many there have to be.
 */
function hosting_api_platform_bulk_listed($filters, $expect) {
  $names = array();
  foreach ($filters as $name => $value) {
    if (!in_array((string) $name, array('name', 'kind', 'state'), TRUE)) {
      $names['all.' . $name] = 1;
    }
    elseif (!is_string($value)) {
      hosting_api_refuse('invalid', '', array('all.' . $name => 'This takes one value, as in the list.'));
    }
  }
  hosting_api_check_names($names, array());
  $nids = array_map('intval', hosting_api_platform_filtered($filters)->fields('n', array('nid'))->orderBy('n.nid')->execute()->fetchCol());
  if (count($nids) !== $expect) {
    hosting_api_refuse('changed', 'The list has changed since it was looked at.', array(), array('total' => count($nids)));
  }
  return $nids;
}

/**
 * Why this task is not queued for this platform now, or '' when it is.
 */
function hosting_api_platform_bulk_refusal($platform, $type) {
  if (!$platform || $platform->type !== 'platform' || !node_access('view', $platform)) {
    return 'There is no such platform.';
  }
  if ($platform->platform_status == HOSTING_PLATFORM_DELETED) {
    return 'The platform is deleted.';
  }
  // Another change of the same platform goes first. Let go at the request's
  // end, after everything is saved.
  if (!hosting_api_try_lock('hosting_api:object:' . $platform->nid)) {
    return 'Something else is being changed about this platform at the moment.';
  }
  $why = hosting_api_task_closed($platform, $type);
  if ($why !== NULL) {
    return $why;
  }
  if (hosting_task_outstanding($platform->nid, 'delete')) {
    return 'The platform is being deleted.';
  }
  if (hosting_api_is_panel_platform($platform)) {
    return 'The panel runs on this platform.';
  }
  $done = array('lock' => HOSTING_PLATFORM_LOCKED, 'unlock' => HOSTING_PLATFORM_ENABLED);
  if (isset($done[$type]) && $platform->platform_status == $done[$type]) {
    return $type === 'lock' ? 'The platform is locked already.' : 'The platform is not locked.';
  }
  return 'This task cannot be started for this platform, or not by you.';
}

/**
 * The ways to build a platform, by the interface's word and the form's.
 */
function hosting_api_platform_ways() {
  return array(
    'own_folder' => 'none',
    'makefile' => 'frommakefile',
    'git_managed' => 'git',
    'git' => 'platform_git',
    'composer' => 'platform_composer',
    'composer_git' => 'platform_composer_git',
  );
}

/**
 * What a caller may send for a platform, and where the platform form has it.
 *
 * As hosting_api_client_fields(), and:
 * - words: of a choice, the interface's word for each value of the form.
 * - way: the one way to build it belongs to.
 * - address: it can hold a login, and is given only without one.
 * - also: other names under which the form complains about it.
 */
function hosting_api_platform_fields() {
  $of = function ($field, $way, $more = array()) {
    return array($field . '][' . LANGUAGE_NONE . '][0][value', 'text', 'way' => $way, 'also' => array($field)) + $more;
  };
  $pull = array('disabled' => '0', 'queue' => '1', 'webhook' => '2', 'manual' => '3');
  return array(
    'name' => array('title', 'text'),
    'path' => array('publish_path', 'text'),
    'web_server' => array('web_server', 'choice'),
    'built' => array('field_deployment_strategy][' . LANGUAGE_NONE, 'choice', 'words' => hosting_api_platform_ways(), 'also' => array('field_deployment_strategy')),
    'makefile' => array('frommakefile][makefile', 'text', 'way' => 'makefile', 'address' => TRUE),
    'makefile_working_copy' => array('frommakefile][make_working_copy', 'yes', 'no' => '0', 'way' => 'makefile'),
    'managed_repository' => array('git][repo_url', 'text', 'way' => 'git_managed', 'address' => TRUE),
    'managed_docroot' => array('git][repo_docroot', 'text', 'way' => 'git_managed'),
    'managed_reference' => array('git][git_ref', 'text', 'way' => 'git_managed'),
    'managed_pull' => array('git][pull_method', 'choice', 'words' => $pull, 'way' => 'git_managed'),
    'managed_close_old_webhook' => array('git][pull_old_end', 'yes', 'way' => 'git_managed'),
    'git_repository' => $of('field_git_repository_url', 'git', array('address' => TRUE)),
    'git_reference' => $of('field_git_reference', 'git'),
    'git_docroot' => $of('field_git_docroot', 'git'),
    'composer_project' => $of('field_composer_project_package', 'composer'),
    'composer_version' => $of('field_composer_project_version', 'composer'),
    'composer_docroot' => $of('field_composer_project_docroot', 'composer'),
    'composer_git_repository' => $of('field_composer_git_project_url', 'composer_git', array('address' => TRUE)),
    'composer_git_reference' => $of('field_composer_git_version', 'composer_git'),
    'composer_git_docroot' => $of('field_composer_git_docroot', 'composer_git'),
  );
}

/**
 * The fields the form has for this person, as the interface describes them.
 *
 * @param object|null $platform
 *   The platform, or NULL for a new one.
 */
function hosting_api_platform_offer($platform) {
  $controls = hosting_api_form_look('platform_node_form', array($platform ? clone $platform : hosting_api_platform_blank()));
  $fields = hosting_api_platform_fields();
  $built = $fields['built'][0];
  // Where the way can be chosen every one that is offered brings its fields,
  // each for that way alone; where it cannot, there are those of its own.
  $ways = isset($controls[$built]) ? array_keys(array_intersect(hosting_api_platform_ways(), array_map('strval', array_keys($controls[$built]['#options'])))) : array(hosting_api_platform_way($platform));
  $offer = array();
  foreach (hosting_api_form_offer($fields, $controls) as $facts) {
    $way = isset($fields[$facts['name']]['way']) ? $fields[$facts['name']]['way'] : NULL;
    if ($way !== NULL && !in_array($way, $ways, TRUE)) {
      continue;
    }
    if ($way !== NULL && isset($controls[$built])) {
      $facts['only_with'] = array(array('name' => 'built', 'value' => $way));
    }
    if ($facts['name'] === 'path') {
      // What the panel puts in front of a folder without a slash.
      $facts['below'] = hosting_api_text(variable_get('hosting_platform_base_path', '/var/aegir/platforms/'));
      if (!$platform) {
        // Left out, it is made of the name.
        $facts['required'] = FALSE;
      }
    }
    $offer[] = $facts;
  }
  return $offer;
}

/**
 * What was sent for a platform, checked for its kinds and against its way.
 *
 * @param string $way
 *   The way it is built, unless another one is sent.
 */
function hosting_api_platform_sent($body, $way, $platform = NULL) {
  $fields = hosting_api_platform_fields();
  $sent = hosting_api_form_sent($body, $fields);
  $way = isset($sent['built']) ? $sent['built'] : $way;
  $other = array();
  foreach ($sent as $name => $value) {
    if (isset($fields[$name]['way']) && $fields[$name]['way'] !== $way) {
      $other[$name] = 'This belongs to another way to build a platform: ' . $fields[$name]['way'] . '. This one is built by ' . $way . '.';
    }
  }
  if ($other) {
    hosting_api_refuse('invalid', '', $other);
  }
  return $sent;
}

/**
 * Submits the platform form as this person, or refuses with what it says.
 *
 * @param array $values
 *   What the form gets beside what was sent, by its own names.
 *
 * @return int
 *   The number of the saved platform.
 */
function hosting_api_platform_submit($platform, $sent, $values = array()) {
  $nid = isset($platform->nid) ? $platform->nid : 0;
  $fields = hosting_api_platform_fields();
  $is_taken = function ($said) use ($sent, $nid) {
    // Of a name that is taken, and nothing else, the code says so.
    if (array_keys($said) !== array('name') || !isset($sent['name']) || trim($sent['name']) === '') {
      return FALSE;
    }
    return (bool) db_query('SELECT n.nid FROM {node} n INNER JOIN {hosting_platform} p ON p.vid = n.vid LEFT JOIN {hosting_context} c ON c.nid = n.nid WHERE n.nid <> :nid AND p.status >= :status AND (n.title = :title OR c.name = :context)', array(
      ':nid' => $nid,
      ':status' => HOSTING_PLATFORM_LOCKED,
      ':title' => $sent['name'],
      ':context' => 'platform_' . _hosting_platform_context_name($sent['name']),
    ))->fetchField();
  };
  $state = hosting_api_form_submit('platform_node_form', array(clone $platform), hosting_api_form_values($sent, $fields) + $values, t('Save'), $sent, $fields, $is_taken);
  if (empty($state['nid'])) {
    throw new Exception('The platform form saved nothing and gave no reason.');
  }
  return (int) $state['nid'];
}

/**
 * The answer to a change of a platform: as it is now, and its Verify.
 *
 * @param int|false $waiting
 *   The Verify that was in the queue before.
 */
function hosting_api_platform_done($nid, $waiting) {
  // What was kept of the platform and of who may see it is from before.
  drupal_static_reset('node_access');
  drupal_static_reset('hosting_api_object');
  $warnings = hosting_api_form_warnings();
  $platform = node_load($nid, NULL, TRUE);
  $task = hosting_task_queued_nid($nid, 'verify');
  if (!$task && $platform->platform_status != HOSTING_PLATFORM_DELETED) {
    // The panel began to move while the form was at work, or something is
    // wrong: a change that is never carried out is none.
    hosting_api_check_takes_changes();
    throw new Exception('The platform form left no Verify.');
  }
  // Somebody's task was waiting already and carries this out as well.
  $shared = $task && $task == $waiting;
  return array(
    'object' => $nid,
    'task' => $task ? $task : 0,
    'data' => array(
      'platform' => node_access('view', $platform) ? hosting_api_platform_facts($platform) : array('nid' => NULL, 'name' => hosting_api_text($platform->title)),
      'task' => $shared ? hosting_api_task_shown(node_load($task)) : ($task ? hosting_api_task_facts(node_load($task)) : NULL),
      'task_was_waiting' => $shared,
      'warnings' => $warnings,
    ),
  );
}

/**
 * Whether the form for a new platform opens for this person.
 */
function hosting_api_platform_check_may_create() {
  if (!hosting_api_page_is_open('node/add/platform')) {
    hosting_api_refuse('not_allowed');
  }
}

/**
 * The node the form for a new platform starts from, as Drupal's page makes it.
 */
function hosting_api_platform_blank() {
  return (object) array(
    'uid' => $GLOBALS['user']->uid,
    'name' => $GLOBALS['user']->name,
    'type' => 'platform',
    'language' => LANGUAGE_NONE,
  );
}

/**
 * The platforms this person may see, under the filters of a request.
 */
function hosting_api_platform_filtered($sent) {
  $query = hosting_api_platforms_query();
  $text = hosting_api_search_text($sent);
  if ($text !== NULL) {
    $query->condition('n.title', hosting_api_like($text), 'LIKE');
  }
  $some = NULL;
  $kind = hosting_api_word($sent, 'kind', array_merge(array('drupal'), array_keys(hosting_api_kinds())));
  if ($kind !== NULL) {
    $some = array();
    foreach (db_query('SELECT nid FROM {hosting_platform}')->fetchCol() as $nid) {
      if (hosting_api_kind($nid) === $kind) {
        $some[] = $nid;
      }
    }
  }
  $state = hosting_api_word($sent, 'state', array('locked', 'newer', 'failed', 'running'));
  if ($state === 'locked') {
    $query->condition('p.status', HOSTING_PLATFORM_LOCKED);
  }
  elseif ($state === 'newer') {
    $newer = array_keys(hosting_api_platform_newer());
    $some = $some === NULL ? $newer : array_intersect($some, $newer);
  }
  elseif ($state !== NULL) {
    hosting_api_sites_in_state($query, $state);
  }
  if ($some !== NULL) {
    $query->condition('n.nid', $some ? $some : array(-1), 'IN');
  }
  return $query;
}

/**
 * Rows of platforms as the list tells them.
 *
 * @param array $rows
 *   With the columns nid, title, publish_path, verified, status and makefile.
 */
function hosting_api_platform_rows($rows) {
  $nids = array();
  $makefiles = array();
  foreach ($rows as $row) {
    $nids[] = $row->nid;
    $makefiles[$row->nid] = $row->makefile;
  }
  if (!$nids) {
    return array();
  }
  $releases = hosting_api_platform_releases($nids);
  $built = hosting_api_platform_built($makefiles);
  $newer = hosting_api_platform_newer();
  $panels = hosting_api_platform_panels();
  $tasks = user_access('access task logs') ? hosting_api_last_tasks($nids) : array();
  // As the panel's list counts them: every one that is there, whoever looks.
  $sites = db_query('SELECT s.platform, COUNT(s.nid) FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.status <> :deleted AND s.platform IN (:nids) GROUP BY s.platform', array(':deleted' => HOSTING_SITE_DELETED, ':nids' => $nids))->fetchAllKeyed();
  $platforms = array();
  foreach ($rows as $row) {
    $nid = (int) $row->nid;
    $platforms[] = array(
      'nid' => $nid,
      'name' => hosting_api_text($row->title),
      'kind' => hosting_api_kind($nid),
      'release' => isset($releases[$nid]) ? hosting_api_text($releases[$nid]) : NULL,
      'status' => hosting_api_platform_status($row->status),
      'place' => hosting_api_platform_place($row->publish_path),
      'built' => $built[$nid],
      'path' => hosting_api_text($row->publish_path),
      'verified' => hosting_api_time($row->verified),
      'sites' => isset($sites[$nid]) ? (int) $sites[$nid] : 0,
      'newer' => isset($newer[$nid]) ? hosting_api_text($newer[$nid]['release']) : NULL,
      'drush_locked' => hosting_api_platform_drush_locked($row->publish_path),
      'panel' => isset($panels[$nid]),
      'task' => isset($tasks[$nid]) ? $tasks[$nid] : NULL,
    );
  }
  return $platforms;
}

/**
 * What the interface says about a platform to a person who sees it.
 */
function hosting_api_platform_facts($platform) {
  $row = (object) array(
    'nid' => $platform->nid,
    'title' => $platform->title,
    'publish_path' => $platform->publish_path,
    'verified' => $platform->verified,
    'status' => $platform->platform_status,
    'makefile' => $platform->makefile,
  );
  list($facts) = hosting_api_platform_rows(array($row));
  $newer = hosting_api_platform_newer();
  $server = hosting_api_reference($platform->web_server);
  $makefile = hosting_api_address($platform->makefile);
  return $facts + array(
    'newer_platform' => isset($newer[$platform->nid]) ? hosting_api_reference($newer[$platform->nid]['nid']) : NULL,
    'web_server' => $server ? $server['name'] : NULL,
    'makefile' => $makefile['value'],
    'git' => hosting_api_platform_git($platform, $facts['built']),
    'composer' => $facts['built'] === 'composer' ? array(
      'project' => hosting_api_platform_field($platform, 'field_composer_project_package'),
      'version' => hosting_api_platform_field($platform, 'field_composer_project_version'),
      'folder' => hosting_api_platform_field($platform, 'field_composer_project_path'),
      'docroot' => hosting_api_platform_field($platform, 'field_composer_project_docroot'),
    ) : NULL,
    'tasks' => hosting_api_site_tasks($platform),
  ) + hosting_api_platform_family($platform) + array(
    'edit' => hosting_api_platform_editable($platform),
    'delete' => hosting_api_platform_deletable($platform),
    'remove_record' => hosting_api_platform_record($platform),
  );
}

/**
 * The platform it was built from, and the last ones built from it.
 *
 * @return array
 *   - built_from: NULL, or the other one's number and name.
 *   - successors: up to three, the newest first, each with its release.
 */
function hosting_api_platform_family($platform) {
  $facts = array('built_from' => NULL, 'successors' => array());
  // The permission of the line "Newer version" on the platform's page.
  if (!function_exists('hosting_tasks_extra_platform_successor_family') || !user_access('create platform_successor task')) {
    return $facts;
  }
  $family = hosting_tasks_extra_platform_successor_family($platform);
  if ($family['from']) {
    $facts['built_from'] = hosting_api_reference($family['from']->platform->nid);
  }
  foreach ($family['built'] as $built) {
    $release = hosting_tasks_extra_platform_release($built->platform);
    $facts['successors'][] = hosting_api_reference($built->platform->nid) + array('release' => $release === '' ? NULL : hosting_api_text($release));
  }
  return $facts;
}

/**
 * The repository a platform's code comes from, or NULL.
 */
function hosting_api_platform_git($platform, $built) {
  if ($built === 'git_managed' && !empty($platform->git['repo_url'])) {
    $address = hosting_api_address($platform->git['repo_url']);
    $said = array($platform->git['repo_path'], isset($platform->git['repo_docroot']) ? $platform->git['repo_docroot'] : '', $platform->git['git_ref']);
  }
  elseif ($built === 'git' || $built === 'composer_git') {
    $names = $built === 'git' ? array('repository_url', 'repository_path', 'docroot', 'reference') : array('project_url', 'path', 'docroot', 'version');
    $prefix = $built === 'git' ? 'field_git_' : 'field_composer_git_';
    $address = hosting_api_address(hosting_api_platform_field($platform, $prefix . $names[0]));
    $said = array();
    foreach (array_slice($names, 1) as $name) {
      $said[] = hosting_api_platform_field($platform, $prefix . $name);
    }
  }
  else {
    return NULL;
  }
  foreach ($said as $i => $text) {
    $said[$i] = strlen((string) $text) ? hosting_api_text($text) : NULL;
  }
  return array('repository' => $address['value'], 'repository_hidden' => $address['hidden'], 'folder' => $said[0], 'docroot' => $said[1], 'reference' => $said[2]);
}

/**
 * The value of a text field of a platform, or NULL.
 */
function hosting_api_platform_field($platform, $name) {
  $value = isset($platform->{$name}[LANGUAGE_NONE][0]['value']) ? (string) $platform->{$name}[LANGUAGE_NONE][0]['value'] : '';
  return $value === '' ? NULL : hosting_api_text($value);
}

/**
 * Whether this person may change a platform. Nobody changes the panel's own.
 */
function hosting_api_platform_is_open($platform) {
  return !hosting_api_is_panel_platform($platform) && hosting_api_page_is_open('node/' . $platform->nid . '/edit');
}

/**
 * What a person may change of a platform, with the revision an edit sends back.
 *
 * @return array|null
 *   NULL for who may change nothing of it.
 */
function hosting_api_platform_editable($platform) {
  if (!hosting_api_platform_is_open($platform)) {
    return NULL;
  }
  return array('revision' => hosting_api_platform_revision($platform), 'fields' => hosting_api_platform_offer($platform));
}

/**
 * A mark of everything an edit can change: it differs when any of it does.
 *
 * A task moves the time of the last Verify and the state, so neither is in it.
 */
function hosting_api_platform_revision($platform) {
  $state = array($platform->title, $platform->publish_path, $platform->web_server, $platform->makefile, $platform->make_working_copy, hosting_api_platform_way($platform));
  foreach (array('repo_url', 'repo_docroot', 'git_ref', 'pull_method') as $name) {
    $state[] = isset($platform->git[$name]) ? $platform->git[$name] : '';
  }
  foreach (hosting_api_platform_fields() as $field) {
    if (isset($field['also']) && isset($field['way'])) {
      $state[] = hosting_api_platform_field($platform, $field['also'][0]);
    }
  }
  return hosting_api_mark(array_map('strval', $state));
}

/**
 * Whether this person can delete a platform, and if not now, why.
 *
 * @return array|null
 *   NULL for who may never.
 */
function hosting_api_platform_deletable($platform) {
  module_load_include('inc', 'hosting_api', 'hosting_api.task');
  $why = hosting_api_task_closed($platform, 'delete');
  if ($why === NULL || hosting_api_is_panel_platform($platform)) {
    return NULL;
  }
  if ($why === '' && db_query('SELECT s.nid FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.platform = :nid AND s.status <> :deleted', array(':nid' => $platform->nid, ':deleted' => HOSTING_SITE_DELETED))->fetchField()) {
    // The panel queues it all the same, and the task ends with that.
    $why = 'There are sites on it. Move or delete them first.';
  }
  return array('open' => $why === '', 'why' => $why === '' ? NULL : $why);
}

/**
 * Whether this person can take the record of a deleted platform away.
 *
 * @return array|null
 *   NULL for who may never, and while the platform is there.
 */
function hosting_api_platform_record($platform) {
  if ($platform->platform_status != HOSTING_PLATFORM_DELETED || !hosting_api_page_is_open('node/' . $platform->nid . '/delete')) {
    return NULL;
  }
  $why = hosting_node_delete_refusal($platform);
  return array('open' => $why === FALSE, 'why' => $why === FALSE ? NULL : hosting_api_form_words($why));
}

/**
 * The word for a platform's status.
 */
function hosting_api_platform_status($status) {
  $words = array(
    HOSTING_PLATFORM_DELETED => 'deleted',
    HOSTING_PLATFORM_LOCKED => 'locked',
    HOSTING_PLATFORM_QUEUED => 'queued',
    HOSTING_PLATFORM_ENABLED => 'enabled',
  );
  return isset($words[$status]) ? $words[$status] : 'unknown';
}

/**
 * Whose code a platform is: "own" of the account, or built by the host.
 */
function hosting_api_platform_place($path) {
  return strpos($path, hosting_api_account_folder() . '/static/') === 0 ? 'own' : 'host';
}

/**
 * The platforms the panel runs on, keyed by number.
 */
function hosting_api_platform_panels() {
  $panels = &drupal_static(__FUNCTION__);
  if (!isset($panels)) {
    // One question for every platform: hosting_api_is_panel_platform() of each.
    $panels = array();
    foreach (db_query('SELECT p.nid, p.publish_path FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid') as $row) {
      if (rtrim($row->publish_path, '/') === DRUPAL_ROOT) {
        $panels[$row->nid] = TRUE;
      }
    }
    $panels += array_fill_keys(db_query("SELECT DISTINCT s.platform FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid INNER JOIN {hosting_package} p ON p.nid = s.profile WHERE s.status <> :deleted AND p.short_name = 'hostmaster'", array(':deleted' => HOSTING_SITE_DELETED))->fetchCol(), TRUE);
  }
  return $panels;
}

/**
 * The release of the system on each platform, as its last Verify found it.
 */
function hosting_api_platform_releases($nids) {
  $releases = db_query("SELECT i.rid, i.version FROM {hosting_package_instance} i INNER JOIN {hosting_package} p ON p.nid = i.package_id WHERE p.package_type = 'platform' AND i.rid IN (:nids) AND i.platform IN (0, i.rid) ORDER BY i.iid DESC", array(':nids' => $nids))->fetchAllKeyed();
  foreach ($nids as $nid) {
    $kind = hosting_api_kind($nid);
    $says = array(
      'backdrop' => 'hosting_backdrop_platform_version',
      'grav' => 'hosting_grav_platform_version',
      'textpattern' => 'hosting_txp_platform_version',
    );
    if (isset($says[$kind]) && function_exists($says[$kind]) && $says[$kind]($nid) !== '') {
      $releases[$nid] = $says[$kind]($nid);
    }
  }
  return array_filter($releases, 'strlen');
}

/**
 * The way a loaded platform is built, in the interface's word.
 */
function hosting_api_platform_way($platform) {
  $built = hosting_api_platform_built(array($platform->nid => $platform->makefile));
  return $built[$platform->nid];
}

/**
 * The way each of some platforms is built, in the interface's words.
 *
 * One from before the panel kept it is told by what it has, as on the form.
 *
 * @param array $makefiles
 *   The makefile of each platform, keyed by its number.
 */
function hosting_api_platform_built($makefiles) {
  $nids = array_keys($makefiles);
  $has = function ($field) use ($nids) {
    $table = 'field_data_' . $field;
    if (!db_table_exists($table)) {
      return array();
    }
    return db_query('SELECT entity_id, ' . $field . "_value FROM {" . $table . "} WHERE entity_type = 'node' AND deleted = 0 AND entity_id IN (:nids)", array(':nids' => $nids))->fetchAllKeyed();
  };
  $words = array_flip(hosting_api_platform_ways());
  $built = array();
  foreach ($has('field_deployment_strategy') as $nid => $strategy) {
    if (isset($words[$strategy])) {
      $built[$nid] = $words[$strategy];
    }
  }
  if (count($built) < count($nids)) {
    foreach (array('composer' => 'field_composer_project_package', 'composer_git' => 'field_composer_git_path', 'git' => 'field_git_repository_url') as $word => $field) {
      foreach (array_filter($has($field), 'strlen') as $nid => $value) {
        $built += array($nid => $word);
      }
    }
    foreach (array_filter($makefiles, 'strlen') as $nid => $makefile) {
      $built += array($nid => 'makefile');
    }
    if (db_table_exists('hosting_git')) {
      foreach (db_query("SELECT nid FROM {hosting_git} WHERE nid IN (:nids) AND repo_url <> ''", array(':nids' => $nids))->fetchCol() as $nid) {
        $built += array($nid => 'git_managed');
      }
    }
  }
  return $built + array_fill_keys($nids, 'own_folder');
}

/**
 * Whether a platform's own Drush is locked, or NULL where it has none.
 *
 * The lock closes these folders of the code, and that is all there is of it: no
 * record of the panel knows, and half a dozen tasks open and close it.
 */
function hosting_api_platform_drush_locked($path) {
  foreach (array('/vendor', '/../vendor') as $vendor) {
    $mode = @fileperms($path . $vendor . '/symfony/console/Input');
    if ($mode !== FALSE) {
      return ($mode & 0500) !== 0500;
    }
  }
  return NULL;
}

/**
 * For which platforms a newer release of the same code stands ready on another
 * platform this person may use.
 *
 * Judged by platform and profile and not by site, from what the last Verify of
 * each has found. The other one is enabled, of the same system and a higher
 * release: of the same major one first, and from Drupal 8 on of a later one
 * too. It has the install profile, and nearly all of the code beside the
 * system's own, and is no code of the host where this is the account's: that
 * is no newer version of it. Whether one site can go there is for its own tasks
 * to say.
 *
 * @return array
 *   Keyed by platform: the number and the release of the best one for its
 *   enabled sites, or of all where it has none, and under "sites" the release
 *   for those of each profile.
 */
function hosting_api_platform_newer() {
  $newer = &drupal_static(__FUNCTION__);
  if (isset($newer)) {
    return $newer;
  }
  $newer = array();
  $all = hosting_api_platform_successors();
  $others = array();
  foreach ($all as $list) {
    $others += $list;
  }
  module_load_include('inc', 'hosting_site', 'hosting_site.form');
  $open = array_flip(hosting_site_open_platforms(array_keys($others), user_load($GLOBALS['user']->uid)));
  $uses = array();
  foreach (db_query('SELECT DISTINCT s.platform, s.profile FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.status = :enabled', array(':enabled' => HOSTING_SITE_ENABLED)) as $row) {
    $uses[$row->platform][] = (int) $row->profile;
  }
  foreach ($all as $nid => $list) {
    $sites = array();
    foreach (array_intersect_key($list, $open) as $other => $facts) {
      $fits = isset($uses[$nid]) ? array_diff(array_intersect($uses[$nid], $facts['profiles']), array_keys($sites)) : array();
      if (!$fits && isset($uses[$nid])) {
        continue;
      }
      $sites += array_fill_keys($fits, $facts['release']);
      if (!isset($newer[$nid])) {
        $newer[$nid] = array('nid' => $other, 'release' => $facts['release']);
      }
    }
    if (isset($newer[$nid])) {
      $newer[$nid]['sites'] = $sites;
    }
  }
  return $newer;
}

/**
 * The platforms that hold a newer release of each platform's code, whoever
 * asks, the best one first, each with its release and its install profiles.
 *
 * Kept until a platform has changed.
 */
function hosting_api_platform_successors() {
  $rows = db_query("SELECT p.nid, p.publish_path, p.status, p.verified, n.changed FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid WHERE n.type = 'platform' AND p.status IN (:there)", array(':there' => array(HOSTING_PLATFORM_ENABLED, HOSTING_PLATFORM_LOCKED)))->fetchAllAssoc('nid', PDO::FETCH_ASSOC);
  if (count($rows) < 2) {
    return array();
  }
  // One whose release is not known is neither older nor newer.
  $releases = preg_grep('/^[0-9]/', hosting_api_platform_releases(array_keys($rows)));
  // What a Verify finds comes with the time of it.
  $sum = md5(serialize(array($rows, $releases)));
  $kept = cache_get('hosting_api:successors');
  if ($kept && $kept->data['sum'] === $sum) {
    return $kept->data['all'];
  }
  $panels = hosting_api_platform_panels();
  $better = array();
  foreach ($releases as $nid => $release) {
    foreach ($releases as $other => $higher) {
      if (isset($panels[$nid]) || isset($panels[$other]) || $rows[$other]['status'] != HOSTING_PLATFORM_ENABLED || hosting_api_kind($nid) !== hosting_api_kind($other)
        || (hosting_api_platform_place($rows[$nid]['publish_path']) === 'own' && hosting_api_platform_place($rows[$other]['publish_path']) !== 'own')
        || !hosting_api_platform_is_newer($release, $higher, hosting_api_kind($nid))) {
        continue;
      }
      $better[$nid][$other] = $higher;
    }
  }
  $all = array();
  $code = $better ? hosting_api_platform_code($better, $releases) : array();
  foreach ($better as $nid => $others) {
    $major = (int) $releases[$nid];
    uasort($others, function ($a, $b) use ($major) {
      // The same major one first, then the highest.
      $same = ((int) $b === $major) - ((int) $a === $major);
      return $same ? $same : version_compare($b, $a);
    });
    foreach ($others as $other => $release) {
      if (hosting_api_platform_holds($code[$nid]['own'], $code[$other]['all'])) {
        $all[$nid][$other] = array('release' => $release, 'profiles' => $code[$other]['profiles']);
      }
    }
  }
  cache_set('hosting_api:successors', array('sum' => $sum, 'all' => $all));
  return $all;
}

/**
 * Whether a release is a later one that sites can go to.
 *
 * A Drupal site up to 7 moves within its major version alone; from 8 on an
 * update leads to the next ones.
 */
function hosting_api_platform_is_newer($release, $other, $kind) {
  if (version_compare($other, $release, '<=')) {
    return FALSE;
  }
  return $kind !== 'drupal' || (int) $release >= 8 || (int) $other === (int) $release;
}

/**
 * The packages of some platforms, as their last Verify found them.
 *
 * @param array $better
 *   Keyed by platform, the platforms it is compared with.
 *
 * @return array
 *   Keyed by platform:
 *   - all: every package on it.
 *   - own: those that do not carry the system's own release.
 *   - profiles: its install profiles.
 */
function hosting_api_platform_code($better, $releases) {
  $nids = array_keys($better);
  foreach ($better as $others) {
    $nids = array_merge($nids, array_keys($others));
  }
  $code = array_fill_keys($nids, array('all' => array(), 'own' => array(), 'profiles' => array()));
  $rows = db_query("SELECT i.rid, i.package_id, i.version, p.package_type FROM {hosting_package_instance} i INNER JOIN {hosting_package} p ON p.nid = i.package_id WHERE i.rid IN (:nids) AND i.platform IN (0, i.rid) AND p.package_type <> 'platform'", array(':nids' => array_unique($nids)));
  foreach ($rows as $row) {
    $code[$row->rid]['all'][$row->package_id] = TRUE;
    if ($row->package_type === 'profile') {
      $code[$row->rid]['profiles'][] = (int) $row->package_id;
    }
    elseif ($row->version !== $releases[$row->rid]) {
      $code[$row->rid]['own'][$row->package_id] = TRUE;
    }
  }
  return $code;
}

/**
 * Whether some packages are nearly all among others.
 */
function hosting_api_platform_holds($own, $all) {
  return !$own || count(array_intersect_key($own, $all)) >= HOSTING_API_SAME_CODEBASE * count($own);
}
